"""Exercise the desktop Git panel in an isolated subfolder."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    folder = root / "project"
    folder.mkdir()
    env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)

    def git(*args):
        subprocess.run(["git", *args], cwd=root, env=env, check=True)

    git("init", "-q")
    (root / ".gitignore").write_text("ignored.txt\n")
    (folder / "example.txt").write_text("committed\n")
    git("add", ".")
    git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "base")
    (folder / "example.txt").write_text("indexed\n")
    git("add", "project/example.txt")
    (folder / "example.txt").write_text("working\n")
    (folder / "new.txt").write_text("new file\n")
    (folder / "ignored.txt").write_text("ignored\n")
    (root / "outside.txt").write_text("outside\n")
    subprocess.run([sys.argv[1], "changes", str(folder)], env=env, check=True)
