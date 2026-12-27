using System.Net.Http.Json;
using System.Runtime.Versioning;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
namespace Ghost.Client.Ai;

public sealed record ToolCall(string Name, JsonElement Args);
public sealed record LlmTurn(string? Text, IReadOnlyList<ToolCall> Calls, JsonNode RawModelContent);

public interface ILlm
{
    /// <param name="contents">Conversation in Gemini "contents" format.</param>
    Task<LlmTurn> GenerateAsync(string system, JsonArray contents, IReadOnlyList<ToolSpec> tools, CancellationToken ct = default);
}

/// <summary>Gemini generateContent client. The API key goes in a header (never in the URL or logs).</summary>
public sealed class GeminiClient(HttpClient http, string apiKey, string model = "gemini-2.5-flash") : ILlm
{
    public async Task<LlmTurn> GenerateAsync(string system, JsonArray contents, IReadOnlyList<ToolSpec> tools, CancellationToken ct = default)
    {
        var body = new JsonObject
        {
            ["systemInstruction"] = new JsonObject { ["parts"] = new JsonArray(new JsonObject { ["text"] = system }) },
            ["contents"] = JsonNode.Parse(contents.ToJsonString()),
            ["tools"] = new JsonArray(new JsonObject { ["functionDeclarations"] = new JsonArray(tools.Select(t => (JsonNode)new JsonObject
                { ["name"] = t.Name, ["description"] = t.Description, ["parameters"] = JsonNode.Parse(t.Parameters.ToJsonString()) }).ToArray()) })
        };
        var req = new HttpRequestMessage(HttpMethod.Post, $"https://generativelanguage.googleapis.com/v1beta/models/{model}:generateContent") { Content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json") };
        req.Headers.Add("x-goog-api-key", apiKey);
        var res = await http.SendAsync(req, ct);
        var text = await res.Content.ReadAsStringAsync(ct);
        if (!res.IsSuccessStatusCode) throw new HttpRequestException($"Gemini error {(int)res.StatusCode}: {Short(text)}");
        var root = JsonNode.Parse(text)!;
        var content = root["candidates"]?[0]?["content"] ?? throw new HttpRequestException("Gemini returned no content (possibly blocked).");
        var parts = content["parts"]?.AsArray() ?? [];
        var calls = parts.Where(p => p?["functionCall"] is not null)
            .Select(p => new ToolCall(p!["functionCall"]!["name"]!.GetValue<string>(), JsonDocument.Parse((p["functionCall"]!["args"] ?? new JsonObject()).ToJsonString()).RootElement.Clone())).ToList();
        var t = string.Concat(parts.Select(p => p?["text"]?.GetValue<string>()));
        return new LlmTurn(string.IsNullOrEmpty(t) ? null : t, calls, content.DeepClone());
    }
    static string Short(string s) => s.Length > 300 ? s[..300] : s;
}

/// <summary>Stores the Gemini key encrypted with Windows DPAPI (current user only). Never written in plain text.</summary>
[SupportedOSPlatform("windows")]
public static class ApiKeyStore
{
    public static string DefaultPath => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "GhostManager", "gemini.key");
    public static void Save(string key, string? path = null)
    {
        path ??= DefaultPath; Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllBytes(path, ProtectedData.Protect(Encoding.UTF8.GetBytes(key), Encoding.UTF8.GetBytes("ghost-gemini"), DataProtectionScope.CurrentUser));
    }
    public static string? Load(string? path = null)
    {
        path ??= DefaultPath; if (!File.Exists(path)) return null;
        try { return Encoding.UTF8.GetString(ProtectedData.Unprotect(File.ReadAllBytes(path), Encoding.UTF8.GetBytes("ghost-gemini"), DataProtectionScope.CurrentUser)); } catch (CryptographicException) { return null; }
    }
    public static void Delete(string? path = null) { path ??= DefaultPath; if (File.Exists(path)) File.Delete(path); }
}

/// <summary>Runs the tool-calling loop: model asks for tools, we execute them, feed results back, until it answers.</summary>
public sealed class AiAgent(ILlm llm, AiTools tools, string language = "ar")
{
    private readonly JsonArray _history = new();
    public const int MaxSteps = 10;

    string System => $@"You are AI YoungBoy, the support assistant inside Ghost Library for GTA V mods on a modded PS4.
Reply in {(language == "ar" ? "Arabic" : "English")}. Be concise and practical. Diagnose by using the tools: check the install log, validate XML, look for duplicate dlclist entries,
conflicts and missing files, and compare the mod's compatibility (game version / CUSA) with what the user tells you. Ask for missing info instead of guessing.
You can only read inside the folder the user granted. You can NOT change anything directly: to fix, call a propose_* tool and then apply_proposal, which asks the user for approval and creates a backup.
Never claim a fix worked unless a tool result confirms it. Mod menus can get online accounts banned; warn about that when relevant.";

    public async Task<string> AskAsync(string userMessage, CancellationToken ct = default)
    {
        _history.Add(new JsonObject { ["role"] = "user", ["parts"] = new JsonArray(new JsonObject { ["text"] = userMessage }) });
        for (int step = 0; step < MaxSteps; step++)
        {
            var turn = await llm.GenerateAsync(System, _history, tools.Specs, ct);
            _history.Add(turn.RawModelContent);
            if (turn.Calls.Count == 0) return turn.Text ?? "";
            var results = new JsonArray();
            foreach (var c in turn.Calls)
            {
                var r = await tools.InvokeAsync(c.Name, c.Args);
                results.Add(new JsonObject { ["functionResponse"] = new JsonObject { ["name"] = c.Name, ["response"] = new JsonObject { ["result"] = r } } });
            }
            _history.Add(new JsonObject { ["role"] = "user", ["parts"] = results });
        }
        return language == "ar" ? "توقفت بعد عدد كبير من الخطوات. أعد صياغة المشكلة." : "Stopped after too many steps. Please rephrase.";
    }
}
