using Microsoft.Data.Sqlite;
namespace Ghost.Backend;

public sealed class Db
{
    private readonly string _cs;
    public Db(string path) { _cs = $"Data Source={path};Foreign Keys=True;Pooling=False"; Init(); }

    public SqliteConnection Open() { var c = new SqliteConnection(_cs); c.Open(); return c; }

    private static void Bind(SqliteCommand cmd, object? args)
    {
        if (args is null) return;
        if (args is IDictionary<string, object?> d) { foreach (var kv in d) cmd.Parameters.AddWithValue("@" + kv.Key, kv.Value ?? DBNull.Value); return; }
        foreach (var p in args.GetType().GetProperties())
            cmd.Parameters.AddWithValue("@" + p.Name, p.GetValue(args) ?? DBNull.Value);
    }

    public int Exec(string sql, object? args = null)
    { using var c = Open(); using var cmd = c.CreateCommand(); cmd.CommandText = sql; Bind(cmd, args); return cmd.ExecuteNonQuery(); }

    public long Insert(string sql, object? args = null)
    { using var c = Open(); using var cmd = c.CreateCommand(); cmd.CommandText = sql + "; SELECT last_insert_rowid();"; Bind(cmd, args); return (long)cmd.ExecuteScalar()!; }

    public List<Dictionary<string, object?>> Query(string sql, object? args = null)
    {
        using var c = Open(); using var cmd = c.CreateCommand(); cmd.CommandText = sql; Bind(cmd, args);
        using var r = cmd.ExecuteReader(); var rows = new List<Dictionary<string, object?>>();
        while (r.Read()) { var d = new Dictionary<string, object?>(); for (int i = 0; i < r.FieldCount; i++) d[r.GetName(i)] = r.IsDBNull(i) ? null : r.GetValue(i); rows.Add(d); }
        return rows;
    }

    public Dictionary<string, object?>? One(string sql, object? args = null) => Query(sql, args).FirstOrDefault();
    public T? Scalar<T>(string sql, object? args = null)
    { using var c = Open(); using var cmd = c.CreateCommand(); cmd.CommandText = sql; Bind(cmd, args); var v = cmd.ExecuteScalar(); return v is null or DBNull ? default : (T)Convert.ChangeType(v, typeof(T)); }

    private void Init()
    {
        InitSchema();
        // migration: accounts created before approval existed stay active
        if (Query("PRAGMA table_info(users)").All(c => (string)c["name"]! != "status"))
            Exec("ALTER TABLE users ADD COLUMN status TEXT NOT NULL DEFAULT 'active'");
    }

    private void InitSchema() => Exec(@"
CREATE TABLE IF NOT EXISTS users(id INTEGER PRIMARY KEY, email TEXT UNIQUE NOT NULL, name TEXT NOT NULL, pass_hash TEXT NOT NULL, role TEXT NOT NULL DEFAULT 'user', created TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS refresh_tokens(token TEXT PRIMARY KEY, user_id INTEGER NOT NULL, expires TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS mods(id INTEGER PRIMARY KEY, publisher_id INTEGER NOT NULL REFERENCES users(id), name TEXT NOT NULL, description TEXT NOT NULL, category TEXT NOT NULL, type TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'review', cover_url TEXT, install_notes TEXT, created TEXT NOT NULL, updated TEXT NOT NULL, downloads INTEGER NOT NULL DEFAULT 0, pending_update INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS mod_versions(id INTEGER PRIMARY KEY, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, version TEXT NOT NULL, region TEXT NOT NULL, game_version TEXT NOT NULL, cusa TEXT NOT NULL, sha256 TEXT NOT NULL, size INTEGER NOT NULL, changelog TEXT, manifest_json TEXT NOT NULL, file_path TEXT NOT NULL, approved INTEGER NOT NULL DEFAULT 0, created TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS media(id INTEGER PRIMARY KEY, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, kind TEXT NOT NULL, url TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS uploads(id TEXT PRIMARY KEY, user_id INTEGER NOT NULL, file_name TEXT NOT NULL, total INTEGER NOT NULL, chunk_size INTEGER NOT NULL, sha256 TEXT NOT NULL, state TEXT NOT NULL, created TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS ratings(user_id INTEGER NOT NULL, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, stars INTEGER NOT NULL, PRIMARY KEY(user_id, mod_id));
CREATE TABLE IF NOT EXISTS comments(id INTEGER PRIMARY KEY, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, user_id INTEGER NOT NULL, body TEXT NOT NULL, created TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS reports(id INTEGER PRIMARY KEY, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, reporter_id INTEGER NOT NULL, reason TEXT NOT NULL, state TEXT NOT NULL DEFAULT 'open', created TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS audit_log(id INTEGER PRIMARY KEY, user_id INTEGER, action TEXT NOT NULL, detail TEXT, at TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS favorites(user_id INTEGER NOT NULL, mod_id INTEGER NOT NULL REFERENCES mods(id) ON DELETE CASCADE, PRIMARY KEY(user_id, mod_id));
");
}

