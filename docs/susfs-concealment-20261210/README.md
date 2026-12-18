# SusFS concealment, 10 December 2026

Source patch on `5aa17dbd8a5c6377d3ad1462ae5d79672b0603ff`. The SusFS native
workflow rebuilds `susfs_guard_lkm.ko` with the pinned Android 16 / 6.12 DDK.

- A same-path rule drops the previous inode when the file is recreated.
- The last priority package list is resolved again every 15 seconds.
- App uids writing `u:r:su:`, `u:r:ksu:`, `u:r:magisk:` or `u:r:zygisk:` are
  accepted on setxattr, post_setxattr and setprocattr when KernelSU's hide flag
  is set, or `selinux_hide_force=1`. Root, system and shell are not matched.
  Missing the KernelSU flag leaves this layer off and does not refuse the module.
- The mountinfo row after `/data_mirror/ref_profiles` is shown one id lower when
  it would skip exactly one id. Parent fields, statx and fdinfo use that displayed
  id. The ART row is not moved, and the su domain still sees real ids.
- While priority filtering is enabled, an umounted caller gets ESRCH from
  getpriority, setpriority, ioprio_get and ioprio_set for every other ordinary
  app UID. The saved package list is not that hide set. Root, system, shell,
  the manager, a profile with umount off, and the caller's own app id still
  see the real result.

The shipped module is the Android 16 DDK rebuild of this source. No phone or
long-uptime validation is claimed.

## 2.4.0 behavior

- kstat spoofs every app uid (`app id >= 10000`), including su-granted apps. The table holds 256 rules.
- App-zygote isolated uids (90000-99999) are forced through the umount gate.
- The shipped module is the Android 16 DDK rebuild. No phone validation is claimed.
