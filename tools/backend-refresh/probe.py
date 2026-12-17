#!/usr/bin/env python3
"""Snapshot official branch heads. No upstream code is executed and no build is started."""
import argparse
from datetime import datetime, timezone
import os
from pathlib import Path
import re
import subprocess
import time

from common import PROJECT, baseline, capture, git_stall_args, git_url, load_config, write_json


def remote_head(url, ref):
    """Resolve one branch. Nova's git host is not GitHub and has answered unreliably."""
    attempts = 1 if url.startswith('https://github.com/') else 3
    last = None
    for attempt in range(attempts):
        try:
            return capture(['git', *git_stall_args(url), 'ls-remote', '--exit-code', url, ref])
        except subprocess.CalledProcessError as error:
            last = error
            if attempt + 1 < attempts:
                time.sleep(5)
    raise last


def probe(project, resolve=None, force_rebuild=False):
    config = load_config(project / 'tools/backend-refresh/targets.json')
    manifests = baseline(project, config)
    heads = {}
    offline = set()
    for name, target in config['backends'].items():
        url = git_url(target)
        ref = 'refs/heads/' + target['branch']
        try:
            answer = resolve(url, ref) if resolve else remote_head(url, ref)
        except subprocess.CalledProcessError:
            # Nova's host can disappear without a GitHub fallback. Keep the
            # reviewed pin and do not rebuild a tree we cannot clone.
            if name != 'sukisu':
                raise
            print(f'Official {name} host did not answer; keeping pin {target["commit"][:12]}',
                  flush=True)
            heads[name] = target['commit']
            offline.add(name)
            continue
        fields = answer.split()
        if len(fields) != 2 or fields[1] != ref or not re.fullmatch(r'[0-9a-f]{40}', fields[0]):
            raise ValueError(f'Could not resolve the official branch head: {name}')
        heads[name] = fields[0]
    return {'schema': 1, 'app_base': capture(['git', 'rev-parse', 'HEAD'], project),
            'created_utc': datetime.now(timezone.utc).isoformat(), 'heads': heads,
            'force_rebuild': force_rebuild,
            'changed': [n for n, sha in heads.items()
                        if n not in offline and (
                            force_rebuild or needs_rebuild(config['backends'][n], sha, manifests[n]))]}


def needs_rebuild(target, upstream_sha, manifest):
    # A reviewed Samsung patch update needs a native rebuild even if upstream
    # has not moved. Do not silently keep the binaries built with the old patch.
    return (target.get('awaiting_build')
            or upstream_sha != target['commit']
            or target['compat_sha256'] != manifest['rebased_patch']['sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--force-rebuild', action='store_true', help='Rebuild every matched pair')
    args = parser.parse_args()
    snapshot = probe(PROJECT, force_rebuild=args.force_rebuild)
    write_json(args.output, snapshot)
    changed = bool(snapshot['changed'])
    print('Changed backends:', ', '.join(snapshot['changed']) if changed else 'none')
    output = os.environ.get('GITHUB_OUTPUT')
    if output:
        with open(output, 'a') as stream:
            stream.write(f'changed={str(changed).lower()}\nbase={snapshot["app_base"]}\n')


if __name__ == '__main__':
    main()
