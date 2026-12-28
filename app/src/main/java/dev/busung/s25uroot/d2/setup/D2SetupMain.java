package dev.busung.s25uroot.d2.setup;

import android.os.Process;
import android.system.*;
import dev.experimental.rmgu.d2.D2Protocol;
import org.json.JSONObject;
import org.xmlpull.v1.XmlPullParser;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.cert.CertificateFactory;
import java.util.*;
import java.util.concurrent.TimeUnit;

/** Fixed-scope app_process entry point; every operation requires existing UID-0 access. */
public final class D2SetupMain {
    private static final String STORE="/data/system/packages.xml";
    private static final File SETUP=new File(D2Protocol.DIRECTORY);
    private static boolean committed;
    public static void main(String[] args) {
        JSONObject result=new JSONObject();
        FileOutputStream guard=null;
        java.nio.channels.FileLock lock=null;
        try {
            if(Process.myUid()!=0)throw new SecurityException("Existing root access is required");
            if(args.length!=2||!List.of("prepare","remove").contains(args[0]))throw new IllegalArgumentException("Invalid fixed setup operation");
            {
                ensureDirectories();
                FileDescriptor fd=Os.open(new File(SETUP,"setup.lock").getPath(),OsConstants.O_CREAT|OsConstants.O_WRONLY|OsConstants.O_NOFOLLOW,0600);
                guard=new FileOutputStream(fd);
                StructStat held=Os.fstat(fd);
                if(!OsConstants.S_ISREG(held.st_mode)||held.st_uid!=0||held.st_gid!=0||(held.st_mode&0077)!=0)throw new IOException("Unexpected setup lock ownership or permissions");
                lock=guard.getChannel().tryLock();
                if(lock==null)throw new IOException("Another D2 setup is already in progress");
            }
            String key=args[1];byte[] der=AbxDocument.unhex(key);
            if(!Arrays.equals(der,CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(der)).getEncoded()))throw new IOException("Certificate is not canonical X.509 DER");
            byte[] original=readStore();PackageTrust trust=new PackageTrust(original);trust.controllerIndex(key);
            StructStat metadata=Os.lstat(STORE);
            if(!OsConstants.S_ISREG(metadata.st_mode)||metadata.st_uid!=1000||metadata.st_gid!=1000)throw new IOException("Unexpected package-registry ownership/type");
            byte[] label=Os.getxattr(STORE,"security.selinux");
            if(label.length==0)throw new IOException("Package-registry SELinux label is unavailable");
            frameworkParse(original);
            result.put("boot_key",bootKey());
            if(args[0].equals("prepare"))prepare(key,trust,result);
            else remove(key,trust,result);
            result.put("ok",true).put("committed",committed);
            System.out.println("RMGU_D2_SETUP_RESULT "+result);
            System.out.flush();
            System.exit(0);
        }catch(Throwable error){
            try{result.put("ok",false).put("committed",committed).put("error",error.getClass().getSimpleName()+": "+error.getMessage());}catch(Exception ignored){}
            System.out.println("RMGU_D2_SETUP_RESULT "+result);System.out.flush();System.exit(1);
        }finally{
            try{if(lock!=null)lock.release();}catch(IOException ignored){}
            try{if(guard!=null)guard.close();}catch(IOException ignored){}
        }
    }
    private static void prepare(String key,PackageTrust initial,JSONObject result)throws Exception {
        String currentBoot=bootKey();
        if(currentBoot.equals("unknown"))throw new IOException("Kernel boot identity is unavailable; preparation was not attempted");
        ensureDirectories();
        File recorded=new File(SETUP,"signer.hex");
        File cleaned=new File(SETUP,"cleanup-boot.txt");
        File stamp=new File(SETUP,"prepared-boot.txt");
        if(cleaned.exists()&&new String(read(cleaned,100),StandardCharsets.US_ASCII).equals(currentBoot))throw new IOException("Fully reboot after cleanup before preparing another setup");
        if(recorded.exists()&&!new String(read(recorded,22000),StandardCharsets.US_ASCII).trim().equals(key)) {
            String previous=new String(read(recorded,22000),StandardCharsets.US_ASCII).trim();
            if(initial.ownedCount(previous)!=0||installedCertificate(initial,D2Protocol.HELPER)!=null||!cleaned.exists())throw new IOException("An older D2 setup must be removed and fully rebooted first");
            receipt(recorded,key.getBytes(StandardCharsets.US_ASCII));
        }
        String preparedBoot=readBootStamp(stamp);
        if(TrustPersistence.isActive(initial.ownedCount(key)!=0,preparedBoot,currentBoot)) {
            // packages.xml already carried this trust through a restart, so Package Manager loaded it at boot.
            // Make sure an ownership receipt exists for future cleanup, and do not request another reboot.
            writeSmall(recorded,key.getBytes(StandardCharsets.US_ASCII));
            result.put("trusted",true).put("active",true).put("reboot",false)
                    .put("status","This signer is already trusted and active for this boot; install the helper now.");
            return;
        }
        // Write the receipt before touching the registry; settle verifies it survives Package Manager
        // delayed/in-flight settings writes, then reboots through native sys.powerctl immediately.
        writeSmall(recorded,key.getBytes(StandardCharsets.US_ASCII));
        receipt(stamp,currentBoot.getBytes(StandardCharsets.US_ASCII));
        TrustPersistence.Store store=registryStore();
        TrustPersistence.settle(true,store,key,(millis)->Thread.sleep(millis));
        long systemServerPid=findSystemServerPid();
        long budget=watchdogBudgetMillis();
        boolean reboot=requestNativeReboot();
        if(reboot)TrustPersistence.watchdog(true,store,key,budget,TrustPersistence.WATCHDOG_INTERVAL_MS,(millis)->Thread.sleep(millis),System::currentTimeMillis,()->systemServerAlive(systemServerPid));
        TrustPersistence.ensureAddedOnce(store,key);
        result.put("trusted",true).put("active",false).put("reboot",reboot)
                .put("status",reboot?"Helper certificate prepared; restarting now."
                        :"Helper certificate prepared on disk, but automatic restart was not available. Fully reboot now.");
    }
    private static void remove(String key,PackageTrust initial,JSONObject result)throws Exception {
        File recorded=new File(SETUP,"signer.hex");
        boolean ownsTrust=recorded.isFile();
        String owned=ownsTrust?new String(read(recorded,22000),StandardCharsets.US_ASCII).trim():key;AbxDocument.unhex(owned);
        // Remove the package first, then edit a freshly re-read registry. Never restore an old package database.
        String installed=installedCertificate(initial,D2Protocol.HELPER);
        if(installed!=null&&!installed.equals(owned))throw new IOException("Installed helper has a different signer; refusing automatic removal");
        if(installed!=null) {
            java.lang.Process child=new ProcessBuilder("/system/bin/pm","uninstall",D2Protocol.HELPER).redirectErrorStream(true).start();
            ByteArrayOutputStream output=new ByteArrayOutputStream();
            Thread drain=new Thread(()->{try{child.getInputStream().transferTo(output);}catch(IOException ignored){}});drain.start();
            if(!child.waitFor(60,TimeUnit.SECONDS)){child.destroyForcibly();throw new IOException("Helper uninstall timed out; retry cleanup after checking Package Manager");}
            drain.join(2000);
            if(child.exitValue()!=0||!output.toString(StandardCharsets.UTF_8).contains("Success"))throw new IOException("Helper uninstall failed: "+output.toString(StandardCharsets.UTF_8));
        }
        removeHelperSettings();
        if(!ownsTrust) {
            result.put("active",false).put("reboot",false)
                    .put("status","Helper removed. No owned trust receipt exists, so pre-existing signature trust was retained. Fully reboot to finish removal.");
            return;
        }
        byte[] fresh=readStore();PackageTrust trust=new PackageTrust(fresh);
        StructStat metadata=Os.lstat(STORE);
        if(!OsConstants.S_ISREG(metadata.st_mode)||metadata.st_uid!=1000||metadata.st_gid!=1000)throw new IOException("Unexpected registry metadata after uninstall; trust cleanup was not attempted");
        if(trust.usedByAnotherSystemPackage(owned))throw new IOException("Helper removed; the signing trust is still used by another system-UID app and was retained");
        int removed=trust.ownedCount(owned);
        TrustPersistence.Store store=registryStore();
        TrustPersistence.settle(false,store,owned,(millis)->Thread.sleep(millis));
        // Record cleanup in this (old) boot before rebooting so another prepare in this boot still refuses.
        receipt(new File(SETUP,"cleanup-boot.txt"),bootKey().getBytes(StandardCharsets.US_ASCII));
        long systemServerPid=findSystemServerPid();
        long budget=watchdogBudgetMillis();
        boolean reboot=requestNativeReboot();
        if(reboot)TrustPersistence.watchdog(false,store,owned,budget,TrustPersistence.WATCHDOG_INTERVAL_MS,(millis)->Thread.sleep(millis),System::currentTimeMillis,()->systemServerAlive(systemServerPid));
        if(new PackageTrust(readStore()).ownedCount(owned)!=0)throw new IOException("D2 certificate removal was not verified");
        result.put("removed_references",removed).put("trusted",false).put("active",false).put("reboot",reboot)
                .put("status",reboot?"Helper removed and D2 trust absent on disk; restarting now."
                        :"Helper removed and D2 trust absent on disk, but automatic restart was not available. Fully reboot to clear the framework's cached trust.");
    }
    private static TrustPersistence.Store registryStore() {
        return new TrustPersistence.Store() {
            @Override public byte[] read()throws Exception { return readStore(); }
            @Override public void replace(byte[] before,byte[] after)throws Exception {
                frameworkParse(after);
                StructStat metadata=Os.lstat(STORE);
                if(!OsConstants.S_ISREG(metadata.st_mode)||metadata.st_uid!=1000||metadata.st_gid!=1000)
                    throw new IOException("Unexpected package-registry ownership/type");
                byte[] label=Os.getxattr(STORE,"security.selinux");
                if(label.length==0)throw new IOException("Package-registry SELinux label is unavailable");
                D2SetupMain.replace(before,after,metadata,label);
            }
        };
    }
    private static String readBootStamp(File file) {
        try {
            if(!file.isFile())return null;
            String value=new String(read(file,128),StandardCharsets.US_ASCII).trim();
            return value.isEmpty()?null:value;
        }catch(Exception ignored){return null;}
    }
    private static long findSystemServerPid() {
        File[] entries=new File("/proc").listFiles();
        if(entries==null)return -1;
        for(File e:entries){
            String name=e.getName();
            boolean digits=!name.isEmpty();
            for(int i=0;i<name.length();i++)if(!Character.isDigit(name.charAt(i))){digits=false;break;}
            if(!digits)continue;
            try {
                byte[] cmd=read(new File(e,"cmdline"),256);
                String value=new String(cmd,StandardCharsets.US_ASCII).replace("\0"," ").trim();
                if(value.equals("system_server"))return Long.parseLong(name);
            }catch(Exception ignored){}
        }
        return -1;
    }
    private static boolean systemServerAlive(long pid) {
        if(pid<=0)return true;
        File dir=new File("/proc/"+pid);
        if(!dir.exists())return false;
        try {
            // A zombie process cannot execute Package Manager code anymore; treat it as gone before init reaps it.
            String stat=new String(read(new File(dir,"stat"),4096),StandardCharsets.US_ASCII);
            int close=stat.lastIndexOf(')');
            if(close>0&&close+2<stat.length()){
                char state=stat.charAt(close+2);
                if(state=='Z'||state=='X')return false;
            }
            byte[] cmd=read(new File(dir,"cmdline"),256);
            if(cmd.length==0)return true;
            String value=new String(cmd,StandardCharsets.US_ASCII).replace("\0"," ").trim();
            return value.isEmpty()||value.equals("system_server")||value.startsWith("system_server ");
        }catch(Exception ignored){return dir.exists();}
    }
    private static long watchdogBudgetMillis() {
        // Native init sends SIGTERM for shutdown_timeout/2 seconds, then SIGKILLs remaining services.
        // Budget covers that window plus margin, while watchdog exits as soon as system_server dies.
        long seconds=6;
        try {
            java.lang.Process p=new ProcessBuilder("/system/bin/getprop","ro.build.shutdown_timeout").redirectErrorStream(true).start();
            String out=new String(p.getInputStream().readNBytes(64),StandardCharsets.US_ASCII).trim();
            p.waitFor(2,TimeUnit.SECONDS);
            if(!out.isEmpty())seconds=Long.parseLong(out.trim());
        }catch(Exception ignored){}
        long halfWindow=seconds>0&&seconds<30?seconds*500L:3000L;
        return Math.max(5000L,Math.min(15000L,halfWindow+2000L));
    }
    private static boolean requestNativeReboot() {
        // /system/bin/reboot sets sys.powerctl and then pauses forever. Calling setprop directly exits as
        // soon as init owns the property, and native sys.powerctl handling never runs Java ShutdownThread
        // or PackageManagerService.shutdown() (which would rewrite packages.xml from stale memory).
        try {
            java.lang.Process p=new ProcessBuilder("/system/bin/setprop","sys.powerctl","reboot,shell").redirectErrorStream(true).start();
            p.getInputStream().readNBytes(4096);
            boolean done=p.waitFor(5,TimeUnit.SECONDS);
            if(done&&p.exitValue()==0)return true;
            if(!done)p.destroyForcibly();
        }catch(Exception ignored){}
        // Fallback: start /system/bin/reboot with all standard streams detached from our stdout pipe so
        // its pause() cannot hold our caller's pipe open, and give it a moment to set sys.powerctl.
        try {
            File devNull=new File("/dev/null");
            new ProcessBuilder("/system/bin/reboot")
                    .redirectInput(ProcessBuilder.Redirect.from(devNull))
                    .redirectOutput(ProcessBuilder.Redirect.to(devNull))
                    .redirectError(ProcessBuilder.Redirect.to(devNull))
                    .start();
            Thread.sleep(300);
            return true;
        }catch(Exception ignored){return false;}
    }
    private static void removeHelperSettings()throws Exception {
        // Fixed private helper files only; no app-data traversal or recursive deletion.
        for(String base:List.of(D2Protocol.SETTINGS_FILE,D2Protocol.EARLY_ROOT_SETTINGS_FILE))
        for(String suffix:List.of("",".new",".bak")) {
            String path=base+suffix;
            try {
                StructStat stat=Os.lstat(path);
                if(!OsConstants.S_ISREG(stat.st_mode)||stat.st_uid!=1000||stat.st_gid!=1000||
                        stat.st_nlink!=1||(stat.st_mode&0077)!=0)throw new IOException("Unexpected D2 helper settings metadata; automatic removal refused");
            }catch(ErrnoException error){if(error.errno==OsConstants.ENOENT)continue;throw error;}
            java.nio.file.Files.delete(new File(path).toPath());
        }
        syncDirectory(new File("/data/system"));
    }
    private static String installedCertificate(PackageTrust trust,String packageName)throws Exception {
        for(AbxDocument.Element p:trust.doc.root.children("package"))if(p.text("name").equals(packageName)) {
            List<AbxDocument.Element> s=p.children("sigs");if(s.size()!=1||s.get(0).children("cert").size()!=1)throw new IOException("Unsupported installed helper signature layout");
            AbxDocument.Element c=s.get(0).children("cert").get(0);
            for(AbxDocument.Token t:c.attributes)if(t.name.equals("key"))return t.text().toLowerCase(Locale.ROOT);
            int i=c.attr("index").integer();if(i<0||i>=trust.table.size()||trust.table.get(i)==null)throw new IOException("Unresolved helper signer");return trust.table.get(i);
        }
        return null;
    }
    private static void frameworkParse(byte[] bytes)throws Exception {
        Object parser=Class.forName("android.util.Xml").getMethod("resolvePullParser",InputStream.class).invoke(null,new ByteArrayInputStream(bytes));
        XmlPullParser xml=(XmlPullParser)parser;int packages=0;
        for(int event=xml.getEventType();event!=XmlPullParser.END_DOCUMENT;event=xml.next())if(event==XmlPullParser.START_TAG&&"package".equals(xml.getName()))packages++;
        if(packages<20)throw new IOException("Android's XML parser did not validate the package document");
    }
    private static byte[] readStore()throws Exception {
        StructStat stat=Os.lstat(STORE);if(!OsConstants.S_ISREG(stat.st_mode)||stat.st_size<6||stat.st_size>24*1024*1024)throw new IOException("Invalid package-store file");
        return read(new File(STORE),24*1024*1024);
    }
    private static byte[] read(File file,int limit)throws IOException {try(FileInputStream in=new FileInputStream(file)){byte[] b=in.readNBytes(limit+1);if(b.length>limit)throw new IOException("File exceeds D2 limit");return b;}}
    private static void ensureDirectories()throws Exception {
        if(!SETUP.exists())Os.mkdir(SETUP.getPath(),0700);
        StructStat stat=Os.lstat(SETUP.getPath());
        if(!OsConstants.S_ISDIR(stat.st_mode)||stat.st_uid!=0||stat.st_gid!=0||(stat.st_mode&0077)!=0)
            throw new IOException("Unexpected D2 setup directory ownership or permissions");

    }
    private static void writeSmall(File file,byte[] bytes)throws Exception {
        if(file.exists()){if(!Arrays.equals(read(file,22000),bytes))throw new IOException("Existing setup receipt does not match this build");return;}
        FileDescriptor fd=Os.open(file.getPath(),OsConstants.O_CREAT|OsConstants.O_EXCL|OsConstants.O_WRONLY|OsConstants.O_NOFOLLOW,0600);
        try(FileOutputStream out=new FileOutputStream(fd)){out.write(bytes);out.getFD().sync();}
        syncDirectory(file.getParentFile());
    }
    private static void receipt(File file,byte[] bytes)throws Exception {
        File temp=new File(SETUP,"receipt-"+UUID.randomUUID()+".tmp");
        writeSmall(temp,bytes);Os.rename(temp.getPath(),file.getPath());syncDirectory(SETUP);
    }
    private static void replace(byte[] original,byte[] patched,StructStat metadata,byte[] label)throws Exception {
        ensureDirectories();String id=UUID.randomUUID().toString();
        File backup=new File(SETUP,"packages-before-"+id+".abx"),stage=new File("/data/system/packages.xml.rmgu-d2-"+id+".new");
        writeNew(backup,original,metadata,label);if(!Arrays.equals(read(backup,24*1024*1024),original))throw new IOException("Backup verification failed");
        try {
            writeNew(stage,patched,metadata,label);frameworkParse(read(stage,24*1024*1024));
            if(java.nio.file.Files.exists(new File("/data/system/packages-backup.xml").toPath(),java.nio.file.LinkOption.NOFOLLOW_LINKS)||java.nio.file.Files.exists(new File("/data/system/packages.xml.bak").toPath(),java.nio.file.LinkOption.NOFOLLOW_LINKS))throw new IOException("Package Manager backup indicates a write in progress; retry after it finishes");
            StructStat current=Os.lstat(STORE);
            if(current.st_ino!=metadata.st_ino||current.st_dev!=metadata.st_dev||!Arrays.equals(readStore(),original))throw new IOException("Package Manager changed the registry during setup; original was not replaced");
            // Stage is already complete, parsed, owned, labelled, and fsynced. No direct truncating writes.
            Os.rename(stage.getPath(),STORE);committed=true;
            syncDirectory(new File("/data/system"));
            verifyMetadata(new File(STORE),metadata,label);
            if(!Arrays.equals(readStore(),patched))throw new IOException("Registry changed after commit; restart before repeating");
        }finally{if(stage.exists())stage.delete();}
    }
    private static void writeNew(File file,byte[] bytes,StructStat metadata,byte[] label)throws Exception {
        FileDescriptor fd=Os.open(file.getPath(),OsConstants.O_CREAT|OsConstants.O_EXCL|OsConstants.O_WRONLY|OsConstants.O_NOFOLLOW,0600);
        try(FileOutputStream out=new FileOutputStream(fd)){out.write(bytes);out.getFD().sync();}
        Os.chown(file.getPath(),metadata.st_uid,metadata.st_gid);Os.chmod(file.getPath(),metadata.st_mode&0777);
        Os.setxattr(file.getPath(),"security.selinux",label,0);verifyMetadata(file,metadata,label);
        FileDescriptor ready=Os.open(file.getPath(),OsConstants.O_RDONLY|OsConstants.O_NOFOLLOW,0);
        try{Os.fsync(ready);}finally{Os.close(ready);}
        syncDirectory(file.getParentFile());
    }
    private static void syncDirectory(File directory)throws Exception {
        FileDescriptor fd=Os.open(directory.getPath(),OsConstants.O_RDONLY|OsConstants.O_NOFOLLOW,0);
        try{if(!OsConstants.S_ISDIR(Os.fstat(fd).st_mode))throw new IOException("Expected a directory for fsync");Os.fsync(fd);}finally{Os.close(fd);}
    }
    private static void verifyMetadata(File file,StructStat original,byte[] label)throws Exception {
        StructStat stat=Os.lstat(file.getPath());
        if(!OsConstants.S_ISREG(stat.st_mode)||stat.st_uid!=original.st_uid||stat.st_gid!=original.st_gid||(stat.st_mode&0777)!=(original.st_mode&0777)||!Arrays.equals(Os.getxattr(file.getPath(),"security.selinux"),label))throw new IOException("Owner/mode/SELinux metadata verification failed");
    }
    private static String bootKey(){try{return "kernel-"+new String(read(new File("/proc/sys/kernel/random/boot_id"),100),StandardCharsets.US_ASCII).trim();}catch(Exception ignored){return "unknown";}}
}
