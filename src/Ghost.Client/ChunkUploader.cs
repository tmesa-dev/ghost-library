using System.Net;
using System.Text.Json;
using Ghost.Core;
namespace Ghost.Client;

public sealed record UploadProgress(long BytesDone, long Total, int ChunksDone, int ChunkCount);

/// <summary>Resumable chunked upload. A small state file remembers the server upload id so a restart continues where it stopped.</summary>
public sealed class ChunkUploader
{
    private readonly GhostApi _api; private readonly string _stateDir; private readonly int _chunkSize; private readonly int _retries;
    public ChunkUploader(GhostApi api, string stateDir, int chunkSize = 4 * 1024 * 1024, int retries = 4)
    { _api = api; _stateDir = stateDir; _chunkSize = chunkSize; _retries = retries; Directory.CreateDirectory(stateDir); }

    sealed record State(string UploadId, string Sha256, long Size, string FileName);

    /// <returns>The completed server upload id.</returns>
    public async Task<string> UploadAsync(string path, IProgress<UploadProgress>? progress = null, CancellationToken ct = default)
    {
        var fi = new FileInfo(path); var sha = await Task.Run(() => Hashing.Sha256File(path), ct);
        var stateFile = Path.Combine(_stateDir, sha + ".json");
        string? id = null; JsonElement st = default;
        if (File.Exists(stateFile))
        {
            var s = JsonSerializer.Deserialize<State>(File.ReadAllText(stateFile));
            if (s is not null && s.Size == fi.Length && s.Sha256 == sha)
            {
                try { st = await _api.UploadStatus(s.UploadId); if (st.GetProperty("state").GetString() == "open") id = s.UploadId; }
                catch (ApiException) { }
            }
        }
        long cs = _chunkSize;
        if (id is null)
        {
            var init = await _api.UploadInit(fi.Name, fi.Length, sha, _chunkSize);
            id = init.GetProperty("id").GetString()!; cs = init.GetProperty("chunkSize").GetInt64();
            File.WriteAllText(stateFile, JsonSerializer.Serialize(new State(id, sha, fi.Length, fi.Name)));
            st = await _api.UploadStatus(id);
        }
        else cs = st.GetProperty("chunkSize").GetInt64();

        int count = (int)((fi.Length + cs - 1) / cs);
        var have = st.GetProperty("received").EnumerateArray().Select(x => x.GetInt32()).ToHashSet();
        long done = have.Sum(n => Math.Min(cs, fi.Length - n * cs));
        progress?.Report(new(done, fi.Length, have.Count, count));

        await using var fs = File.OpenRead(path);
        for (int n = 0; n < count; n++)
        {
            if (have.Contains(n)) continue;
            ct.ThrowIfCancellationRequested();
            var len = (int)Math.Min(cs, fi.Length - n * cs); var buf = new byte[len];
            fs.Seek(n * cs, SeekOrigin.Begin); await fs.ReadExactlyAsync(buf, ct);
            await WithRetry(() => _api.UploadChunk(id, n, buf), ct);
            done += len; have.Add(n); progress?.Report(new(done, fi.Length, have.Count, count));
        }
        try { await WithRetry(() => _api.UploadComplete(id), ct); }
        catch (ApiException ex) when (ex.Status == HttpStatusCode.UnprocessableEntity) { File.Delete(stateFile); throw; }
        File.Delete(stateFile);
        return id;
    }

    async Task<JsonElement> WithRetry(Func<Task<JsonElement>> op, CancellationToken ct)
    {
        for (int attempt = 0; ; attempt++)
        {
            try { return await op(); }
            catch (Exception ex) when (attempt < _retries && ex is HttpRequestException or TaskCanceledException && !ct.IsCancellationRequested)
            { await Task.Delay(TimeSpan.FromMilliseconds(200 * Math.Pow(2, attempt)), ct); }
        }
    }
}
