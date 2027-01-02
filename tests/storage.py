"""Exercise separate app processes against a temporary profile."""
import json
import os
import secrets
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from contextlib import closing
from pathlib import Path

executable, scenario = sys.argv[1:]


def run(mode, path):
    # These flows exercise several settings pages and animated menus in a single process.
    timeout = 20 if mode in ("computer-control", "computer-screen", "browser-control", "configure", "configured", "schedules", "after-side-chat") else 10
    if mode == "rewind":
        timeout = 90
    return subprocess.check_output([executable, mode, str(path)], text=True, timeout=timeout).strip()


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    db = root / "profile.sqlite3"
    if scenario == "computer-control":
        run("computer-control", db)
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("INSERT INTO ariamist_image_models SELECT model_id,version FROM ariamist_models WHERE model_id='test'")
        run("computer-screen", db)
    elif scenario == "browser-control":
        run("browser-control", db)
        with closing(sqlite3.connect(db)) as conn:
            settings = dict(conn.execute("SELECT key, value FROM ariamist_settings"))
            assert settings["show_context_usage"] == "off" and settings["browser_control"] == "on"
    elif scenario == "restart":
        first = run("write", db)
        assert first and first == run("read", db) == run("read", db)
        with closing(sqlite3.connect(db)) as conn:
            assert conn.execute("SELECT count(*) FROM ariamist_models").fetchone() == (1,)
            assert conn.execute("SELECT value FROM ariamist_settings WHERE key='last_session'").fetchone() == (first,)
        # Simulate an old profile, abort its first whole-tree write and retry twice.
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.executescript("""
                DELETE FROM ariamist_settings WHERE key='project_tree/v1';
                CREATE TRIGGER fail_tree BEFORE INSERT ON ariamist_settings
                WHEN NEW.key='project_tree/v1' BEGIN SELECT RAISE(ABORT, 'retry'); END;
            """)
        run("invalid", db)
        with closing(sqlite3.connect(db)) as conn, conn:
            assert conn.execute("SELECT value FROM ariamist_settings WHERE key='project_tree/v1'").fetchone() is None
            conn.execute("DROP TRIGGER fail_tree")
        assert run("read", db) == first == run("read", db)
        with closing(sqlite3.connect(db)) as conn:
            tree = json.loads(conn.execute("SELECT value FROM ariamist_settings WHERE key='project_tree/v1'").fetchone()[0])
            assert tree["nodes"] == [] and tree["chats"] == {}
    elif scenario == "locale":
        run("locale", db)
        run("localized", db)
    elif scenario == "schedules":
        run("schedules", db)
        with closing(sqlite3.connect(db)) as conn:
            tasks = json.loads(conn.execute(
                "SELECT value FROM ariamist_settings WHERE key='scheduled-prompts/v1'").fetchone()[0])
            panes = [json.loads(value) for value, in conn.execute(
                "SELECT value FROM ariamist_settings WHERE key LIKE 'right_sidebar/%'")]
            assert len(panes) == 2 and all(p["shown"] for p in panes), panes
            assert sorted(p["tabs"] for p in panes) == [[0, 1], [1]], panes
            assert len(tasks) == 1 and tasks[0]["prompt"] == "repeat" and not tasks[0]["enabled"]
    elif scenario == "models":
        token = secrets.token_hex(32)
        os.environ["ARIAMIST_TEST_TOKEN"] = token
        output = run("configure", db)
        output += run("configured", db)
        output += run("remembered", db)
        del os.environ["ARIAMIST_TEST_TOKEN"]
        assert token not in output
        assert all(token.encode() not in path.read_bytes() for path in root.iterdir() if path.is_file())
        with closing(sqlite3.connect(db)) as conn:
            pairs = conn.execute(
                "SELECT m.version,r.effort FROM ariamist_model_reasoning r "
                "JOIN ariamist_models m ON m.model_id=r.model_id AND m.version=r.version "
                "WHERE m.name IN ('model-a','model-b') ORDER BY m.version").fetchall()
            limits = conn.execute("SELECT version,context_window,max_output_tokens FROM ariamist_model_limits ORDER BY version").fetchall()
            assert limits == [(2, 65536, 4096), (3, 65536, 2048), (4, 65536, 2048)], limits
            assert pairs == [(1, ""), (2, "low"), (3, "low"), (4, "high")], pairs
    elif scenario == "rewind":
        logs = root / "logs"
        logs.mkdir()
        log = logs / "ariamist.log"
        with log.open("wb") as stream:
            stream.truncate(5 * 1024 * 1024)
        run("failure-details", db)
        assert (logs / "ariamist.log.1").stat().st_size == 5 * 1024 * 1024
        session = run("rewind", db)
        assert session and run("reopen-rewind", db) == session
        assert run("skip-rewind", db) != session and not (logs / "skip-once").exists()
        text = log.read_text()
        for expected in ("virtual item 0", "[redacted]", "schema_version=", "revision=", "commit_id=",
                         "events=", "rewind session_id=", "skip session_id=" + session):
            assert expected in text, expected
        assert "private-sentinel" not in text and "Echo: rewind" not in text
    elif scenario == "side-chat":
        run("side-prompt", root / "side-prompt.sqlite3")
        archived = run("side-chat", db)
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("UPDATE ariamist_settings SET value=? WHERE key='last_session'", (archived,))
        run("after-side-chat", db)
        assert all(b"temporary followup" not in path.read_bytes() for path in root.iterdir() if path.is_file())
    elif scenario == "recovery":
        for mode in ("limited", "timeout", "partial", "malformed"):
            run(mode, root / (mode + ".sqlite3"))
    elif scenario == "retry-input":
        run("retry-input", db)
        run("retried", db)
    elif scenario == "metadata":
        archived = run("archive", db)
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("UPDATE ariamist_settings SET value=? WHERE key='last_session'", (archived,))
        run("unarchive", db)
        run("deleted", db)
    elif scenario == "store":
        run("store", db)
    elif scenario == "interrupted":
        run("store", db)
        # Hold the real CommitAsync transaction between receipt insertion and revision publication.
        # Force uncommitted dirty pages into the WAL so the parent observes a write before killing it.
        with closing(sqlite3.connect(db)) as conn:
            assert conn.execute("PRAGMA journal_mode").fetchone() == ("wal",)
            conn.executescript("""
                CREATE TABLE spill (data BLOB);
                CREATE TRIGGER interrupt AFTER INSERT ON agentkit_store_commits
                WHEN NEW.commit_id = 'interrupted' BEGIN
                    INSERT INTO spill VALUES(zeroblob(8388608));
                    SELECT (WITH RECURSIVE delay(n) AS (
                        VALUES(0) UNION ALL SELECT n+1 FROM delay WHERE n<100000000
                    ) SELECT max(n) FROM delay);
                END;
            """)
            conn.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        wal = Path(str(db) + "-wal")
        with subprocess.Popen([executable, "interrupt", str(db)]) as writer:
            try:
                deadline = time.monotonic() + 8
                while not wal.exists() or wal.stat().st_size < 1048576:
                    if writer.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("Failed to observe uncommitted WAL frames")
                    time.sleep(0.005)
                with closing(sqlite3.connect(db)) as reader:
                    assert reader.execute("SELECT revision FROM agentkit_store_meta").fetchone() == (1,)
                    assert reader.execute("SELECT record_key FROM agentkit_store_records ORDER BY record_key").fetchall() == [("a",), ("b",)]
            finally:
                if writer.poll() is None:
                    writer.kill()
            assert writer.wait(timeout=5) != 0
        with closing(sqlite3.connect(db)) as conn:
            assert conn.execute("PRAGMA integrity_check").fetchone() == ("ok",)
            assert conn.execute("SELECT commit_id FROM agentkit_store_commits").fetchall() == [("initial",)]
            assert not conn.execute("SELECT 1 FROM spill").fetchall()
        run("store", db)
    elif scenario == "upgrade":
        session = run("write", db)
        # Recreate the phase-one profile before additive attachment and edit tables.
        additions = ("ariamist_images", "ariamist_image_models", "ariamist_file_receipts", "ariamist_model_reasoning", "ariamist_model_limits")
        with closing(sqlite3.connect(db)) as conn, conn:
            for table in additions:
                conn.execute(f"DROP TABLE {table}")
            conn.executemany("INSERT OR REPLACE INTO ariamist_settings VALUES (?,?)",
                             [("appearance", "light"), ("language", "zh"), ("default_model", "ariamist.echo")])
            conn.execute("PRAGMA user_version=0")  # Deliberate schema/version mismatch.
        run("invalid", db)
        backup, = root.glob("*.bak")
        db.rename(root / "failed.sqlite3")
        assert not list(root.glob("profile.sqlite3-*"))
        shutil.copyfile(backup, db)
        with closing(sqlite3.connect(db)) as conn, conn:
            assert conn.execute("PRAGMA integrity_check").fetchone() == ("ok",)
            assert conn.execute("PRAGMA user_version").fetchone() == (0,)
            # Only this generated fixture is known to have a v1 schema.
            conn.execute("PRAGMA user_version=1")
        assert session == run("read", db) == run("read", db)
        with closing(sqlite3.connect(db)) as conn:
            settings = dict(conn.execute("SELECT key,value FROM ariamist_settings"))
            assert settings["last_session"] == session and settings["model/last"] == "ariamist.echo" and "default_model" not in settings
            assert settings["language"] == "zh" and settings["appearance"] == "light"
            assert set(additions) <= {r[0] for r in conn.execute("SELECT name FROM sqlite_master WHERE type='table'")}
    elif scenario == "migration":
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("CREATE TABLE ariamist_models (legacy INTEGER)")
            conn.execute("INSERT INTO ariamist_models VALUES (42)")
        run("invalid", db)
        backup, = root.glob("*.bak")
        for file in (db, backup):
            with closing(sqlite3.connect(file)) as conn:
                assert conn.execute("PRAGMA user_version").fetchone() == (0,)
                assert conn.execute("SELECT * FROM ariamist_models").fetchone() == (42,)
                assert not conn.execute("SELECT name FROM sqlite_master WHERE name LIKE 'agentkit_%'").fetchall()
        with closing(sqlite3.connect(db)) as conn, conn:
            conn.execute("ALTER TABLE ariamist_models RENAME TO legacy")
        run("write", db)
        with closing(sqlite3.connect(db)) as conn:
            assert conn.execute("PRAGMA user_version").fetchone() == (1,)
            assert conn.execute("SELECT * FROM legacy").fetchone() == (42,)
        damaged = root / "damaged.sqlite3"
        damaged.write_bytes(b"malformed database")
        run("invalid", damaged)
        assert damaged.read_bytes() == b"malformed database"
