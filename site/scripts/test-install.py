"""Run the public script with isolated fake package managers and no root access."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

public = Path(__file__).resolve().parents[1] / "public"


def check(manager, *, arch="x86_64", corrupt=False, root=True):
    with tempfile.TemporaryDirectory() as tmp:
        prefix = Path(tmp)
        env = dict(PATH=tmp, TMPDIR=tmp, KEY=str(public / "ariamist.asc"))
        for tool in ("mktemp", "sha256sum", "cat", "rm", "rmdir"):
            (prefix / tool).symlink_to(shutil.which(tool))

        def stub(name, body):
            path = prefix / name
            path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
            path.chmod(0o755)

        stub("id", "echo 0" if root else "echo 1000")
        stub("uname", f"echo {arch}")
        stub("curl", 'for dest do :; done\n' + ('echo corrupt >"$dest"' if corrupt else 'cat "$KEY" >"$dest"'))
        stub("install", 'cat "$2" >"$TMPDIR/${3##*/}"')
        stub("dpkg" if manager == "apt-get" else "rpm", "echo amd64")
        stub(manager, 'echo "$*" >>"$TMPDIR/calls"')
        for _ in range(2):
            result = subprocess.run(["/bin/sh"], input=(public / "install.sh").read_bytes(),
                                    env=env, capture_output=True)
            if not root or corrupt or arch != "x86_64":
                assert result.returncode != 0
                assert not (prefix / "calls").exists()
                assert not list(prefix.glob("ariamist.*")) and not (prefix / "RPM-GPG-KEY-ariamist").exists()
                return
            assert result.returncode == 0, result.stderr
        apt = manager == "apt-get"
        key = prefix / ("ariamist.asc" if apt else "RPM-GPG-KEY-ariamist")
        assert key.read_bytes() == (public / "ariamist.asc").read_bytes()
        calls = (prefix / "calls").read_text().splitlines()
        assert len(calls) == 2 and all(("update" if apt else "makecache") in c for c in calls)
        if apt:
            config = (prefix / "ariamist.list").read_text()
            assert config.count("deb ") == 1 and "signed-by=/etc/apt/keyrings/ariamist.asc" in config
        else:
            config = (prefix / "ariamist.repo").read_text().splitlines()
            assert config.count("[ariamist]") == 1 and "gpgcheck=1" in config and "repo_gpgcheck=1" in config


for manager in ("apt-get", "dnf"):
    check(manager)
    check(manager, corrupt=True)
    check(manager, arch="aarch64")
    check(manager, root=False)
