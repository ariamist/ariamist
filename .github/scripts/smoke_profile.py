"""Profile checks shared by the packaged desktop and Android smoke tests."""

ECHO = "ariamist.echo"


def committed_session(db, *, require_echo=False):
    """Startup commits last_session before model selection is persisted."""
    row = db.execute("SELECT value FROM ariamist_settings WHERE key='last_session'").fetchone()
    if not row or not row[0]:
        return None
    session = row[0]
    if require_echo:
        choice = db.execute(
            "SELECT p.model_id, s.value FROM ariamist_preferences p "
            "JOIN ariamist_settings s ON s.key='model/last' WHERE p.session_id=?", (session,)
        ).fetchone()
        if choice != (ECHO, ECHO):
            return None
    return session
