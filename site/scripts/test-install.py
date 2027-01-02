"""Exercise both installation paths with temporary system directories and fake package managers."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

public = Path(__file__).resolve().parents[1] / "public"
hooks = public.parents[1] / "platform/linux/package"


def check(manager, *, arch="x86_64", corrupt=False, root=True):
    with tempfile.TemporaryDirectory() as tmp:
        prefix = Path(tmp)
        env = dict(PATH=tmp, TMPDIR=tmp, KEY=str(public / "ariamist.asc"))
        for tool in ("mktemp", "sha256sum", "cat", "rm", "rmdir", "install", "cmp", "grep", "sh"):
            (prefix / tool).symlink_to(shutil.which(tool))

        def stub(name, body):
            path = prefix / name
            path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
            path.chmod(0o755)

        stub("id", "echo 0" if root else "echo 1000")
        stub("uname", f"echo {arch}")
        stub("curl", 'for dest do :; done\n' + ('echo corrupt >"$dest"' if corrupt else 'cat "$KEY" >"$dest"'))
        stub("dpkg" if manager == "apt-get" else "rpm", "echo amd64")
        stub(manager, '''echo "$*" >>"$TMPDIR/calls"
case " $* " in
  *" install "*) step=install ;;
  *) step=refresh ;;
esac
if [ "${FAIL:-}" = "$step" ]; then exit 42; fi''')
        apt = manager == "apt-get"
        key = prefix / ("etc/apt/keyrings/ariamist.asc" if apt else "etc/pki/rpm-gpg/RPM-GPG-KEY-ariamist")
        source = prefix / ("etc/apt/sources.list.d/ariamist.list" if apt else "etc/yum.repos.d/ariamist.repo")
        script = prefix / "install.sh"
        script.write_text((public / "install.sh").read_text().replace("/etc/", f"{tmp}/etc/")
                          .replace("/usr/share/ariamist/", f"{public}/"))
        for _ in range(2):
            result = subprocess.run(["/bin/sh"], input=script.read_bytes(), env=env, capture_output=True)
            if not root or corrupt or arch != "x86_64":
                assert result.returncode != 0
                assert not (prefix / "calls").exists()
                assert not key.exists() and not source.exists()
                return
            assert result.returncode == 0, result.stderr
        assert b"Ariamist installed." in result.stdout
        assert key.read_bytes() == (public / "ariamist.asc").read_bytes()
        calls = (prefix / "calls").read_text().splitlines()
        assert len(calls) == 4 and calls[:2] == calls[2:], calls
        refresh, install = (call.split() for call in calls[:2])
        assert install == (["install", "-y", "--no-remove", "ariamist"] if apt else ["-y", "install", "ariamist"])
        config = source.read_text()
        if apt:
            assert refresh[0] == "update" and f"Dir::Etc::sourcelist={source}" in refresh
            assert "APT::Update::Error-Mode=any" in refresh
            assert config.count("deb ") == 1 and f"signed-by={key}" in config
        else:
            required = {"makecache", "-y", "--refresh", "--repo=ariamist", "--setopt=ariamist.skip_if_unavailable=False"}
            assert required <= set(refresh), refresh
            assert f"gpgkey=file://{key}" in config and config.count("[ariamist]") == 1
            assert {"gpgcheck=1", "repo_gpgcheck=1"} <= set(config.splitlines())

        # A failed refresh must not install from stale metadata. Neither error
        # may be hidden by a success message at the end of the pipeline.
        for step, expected in (("refresh", calls[:1]), ("install", calls[:2])):
            result = subprocess.run(["/bin/sh"], input=script.read_bytes(), env=dict(env, FAIL=step), capture_output=True)
            assert result.returncode == 42 and b"Ariamist installed." not in result.stdout
            calls.extend(expected)
            assert (prefix / "calls").read_text().splitlines() == calls

        # Install hooks must work offline without starting a second package manager.
        (prefix / "curl").unlink()
        hook = (hooks / ("postinst" if apt else "rpm_post.sh")).read_text()
        hook = hook.replace("/usr/share/ariamist/install.sh", str(script))

        def run_hook(upgrade=False):
            if apt:
                args = ["configure", "0.1.0"] if upgrade else ["configure"]
            else:
                args = ["2" if upgrade else "1"]
            subprocess.run(["/bin/sh", "-c", hook, "postinst", *args], env=env, check=True, capture_output=True)
            assert (prefix / "calls").read_text().splitlines() == calls

        def check_custom():
            run_hook()
            result = subprocess.run(["/bin/sh"], input=script.read_bytes(), env=env, capture_output=True)
            assert result.returncode != 0 and b"Automatic installation skipped" in result.stderr
            assert (prefix / "calls").read_text().splitlines() == calls

        key.unlink()
        source.unlink()
        run_hook(upgrade=True)
        assert not key.exists() and not source.exists()
        run_hook()
        assert key.read_bytes() == (public / "ariamist.asc").read_bytes() and source.read_text() == config
        key.unlink()
        run_hook()
        assert key.read_bytes() == (public / "ariamist.asc").read_bytes()
        disabled = "# " + config if apt else config.replace("enabled=1", "enabled=0")
        source.write_text(disabled)
        check_custom()
        assert source.read_text() == disabled
        other = source.with_name("custom.sources" if apt else "custom.repo")
        source.rename(other)
        check_custom()
        assert not source.exists()
        other.unlink()
        key.write_text("unexpected")
        run_hook()
        assert not source.exists() and key.read_text() == "unexpected"


for manager in ("apt-get", "dnf"):
    check(manager)
    check(manager, corrupt=True)
    check(manager, arch="aarch64")
    check(manager, root=False)
