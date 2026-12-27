# Ghost Library

Mod library for GTA V on modded PS4. Parts:

| Part | Folder | Status |
|---|---|---|
| Shared logic (dlclist editor, path policy, install transaction + rollback, SHA-256, install registry) | `src/Ghost.Core` | Done, 22 tests |
| Backend (accounts, roles, mods, chunked/resumable upload, search, ratings, comments, reports, audit) | `src/Ghost.Backend` | Done, 11 integration tests |
| Client library (API, resumable uploader, AI tools, Gemini client) | `src/Ghost.Client` | Done, 15 tests |
| **Ghost Manager** (Windows publisher app, AR/EN) | `src/Ghost.Manager` (`-p:Edition=Publisher`) | Done; installer built and tested |
| **Ghost Owner** (same app, owner edition: approve accounts, review mods, audit log) | `src/Ghost.Manager` (`-p:Edition=Owner`) | Done; logged in and listed pending accounts against a live server |
| **Ghost Library for PS4 (`Ghost-Library.pkg`)** | `ps4/` | Built, **not tested on hardware** (see "PS4 status") |

Design notes: `docs/ARCHITECTURE.md`.

## Requirements
- .NET 10 SDK (build). End users of Ghost Manager need nothing: the installer bundles the runtime.
- Windows 10/11 x64 for Ghost Manager.

## Run the tests
```powershell
dotnet test        # Core 22, Backend 13, Client 28; PS4 install engine: `bash ps4/run-tests.sh` (89 checks, Linux)
```
Note: keep the checkout path short (e.g. `C:\gl`); very long paths break the test host on Windows.

## Run the server
```powershell
$env:ASPNETCORE_URLS = "http://0.0.0.0:5080"
$env:Ghost__DataDir = "D:\ghost-data"          # database, uploaded files, jwt.key (auto-generated)
$env:Ghost__AdminEmail = "you@example.com"      # whoever registers with this email becomes admin
dotnet run --project src/Ghost.Backend --no-launch-profile
```
Other settings (env `Ghost__X` or appsettings): `JwtKey` (>=32 chars, otherwise generated into DataDir/jwt.key), `AllowedRoots` (array; default `["/data/orbx/gta"]` — the ONLY console locations a mod may write to), `MaxFileBytes` (default 2 GB), `AuthRateLimit` (per IP per minute, default 30), `RequireApproval` (default **true**: see below).

The server speaks plain HTTP. Put it behind a TLS reverse proxy (Caddy / nginx / IIS) before exposing it to the internet; tokens and passwords must not travel over plain HTTP.

Self-contained server build: `dotnet publish src/Ghost.Backend -c Release -r win-x64 --self-contained -o dist/backend`.

## PS4 language and fonts
The console app is English or Arabic (R3 on the list, or Setup > Language; saved as `lang=` in `settings.cfg`). Arabic is shaped (letters joined) and laid out right-to-left by our own code in `core.cpp` (tested), drawn with bundled Noto Sans / Noto Sans Arabic (SIL OFL, `ps4/fonts/`), and the whole screen mirrors. `ps4/preview.sh` renders a sample on your PC without a console. Not tested on real hardware.

## Hiding the server from users
Publishers are never asked for a server address when the build has one baked in: `dotnet publish src/Ghost.Manager -p:Edition=Publisher -p:GhostServer=https://your.server` (the PS4 app already bakes it: `ps4/build-pkg.sh https://your.server`). Without `GhostServer` the Manager still shows the server box. Ghost Owner always shows it. Error messages no longer print the address.

## AI YoungBoy on the PS4 (and sounds, menu)
When a download, hash check or install fails, the PS4 app offers "AI YoungBoy": it sends the error, the mod name and the last lines of the app log to **your Ghost server** (`POST /ai/help`), which asks Gemini and returns a short explanation. The Gemini key lives only on the server: set `Ghost__GeminiKey` (and optionally `Ghost__GeminiModel`, `Ghost__AiRateLimit` = per IP per minute, default 6, `Ghost__AiDailyLimit` = per day for everyone, default 300). Without a key the app says the helper is not set up. The reply is shown as text only; the helper cannot change anything.
The list screen has a menu on the right (Right on the D-pad opens it, Left/Circle returns): categories, type, sort, settings and language. Sounds are synthesised in code (move, select, back, success, warning, error). Layout checked with `ps4/preview.sh` (renders the real screens on your PC); sound, controller feel and hardware behaviour are not tested.

## Joining and approval (default ON)
No public accounts. Set `Ghost__AccessPassword` on the server and give that shared password to the people you want as publishers. In **Ghost Manager** they type it plus any display name; the server mints a private device credential (stored DPAPI-encrypted on their PC) and the request is **pending**; their app waits. You approve or decline in **Ghost Owner** (Accounts); approval makes the device a publisher and it signs in directly from then on. Declined/unknown devices are blocked. Open registration and self-service "become publisher" are refused while approval is on (`Ghost__RequireApproval=false` opens the server).
**Ghost Owner is private: never publish `Ghost-Owner-Setup.exe`** (it is built in `dist\` only, has no update source, and is absent from `update.json`). Owner account: set `Ghost__AdminEmail` and register that email first; Ghost Owner signs in with that email and password. Accounts created before approval existed stay active.

## Updates (forced, signed, choose the source)
Ghost Manager and the PS4 app check (Ghost Owner has no updater: rebuild and reinstall it yourself) for updates at start. **If a newer version exists the app cannot be used until it is installed**: Windows apps show a window with only "Update now" or "Exit", download the installer, verify it, run it silently (UAC prompt) and reopen the new version. On PS4 the app shows an "Update required" screen, downloads and verifies the new `.pkg` into `/data/ghost/updates/`, and stays on that screen: **a homebrew app cannot install packages itself**, so you install the `.pkg` with your package installer and restart. If the update source cannot be reached the app carries on (it never locks you out because a website is down).

*Update source* (the "region" you download from): **GitHub** (releases of this repo), **Ghost server** (`<server>/updates/`, served from `<DataDir>/updates`, handy where GitHub is blocked) or a **custom URL** (any static host). Windows: dropdown on the sign-in screen. PS4: setup screen (OPTIONS) -> "App update source"; a custom base URL is set in `/data/ghost/settings.cfg` (`update_url=`).

Trust: `update.json` lists the version and the SHA-256 of each file; `update.sig` is an ECDSA P-256 signature of it. The **public key is compiled into the Windows apps**, so no source (even a hijacked GitHub account or mirror) can push code you did not sign. The **PS4 app cannot check the signature** (no crypto library linked): it relies on HTTPS plus the SHA-256. "Forced" is enforced by the client; someone who edits their own copy can skip it.

Releasing (owner only, signing key never goes in the repo):
```powershell
dotnet run --project release/Ghost.Release -- keygen $env:APPDATA\GhostRelease      # ONCE. Back up update-signing.pem! Losing it means existing installs can never be updated again.
# bump <Version> in src/Ghost.Manager/Ghost.Manager.csproj and APP_VERSION in ps4/ghost_library/Makefile, build the three files into dist\, then:
dotnet run --project release/Ghost.Release -- manifest dist 1.3.4 "What's new" $env:APPDATA\GhostRelease\update-signing.pem
gh release create v1.3.4 dist/update.json dist/update.sig dist/Ghost-Manager-Setup.exe dist/Ghost-Library.pkg   # never the Owner installer
# optional mirror: copy those same 5 files into <server DataDir>/updates/
```
The GitHub source only works for people who can read the repository's releases, i.e. the repo (or a separate releases repo) must be **public**.

## Roles and publishing flow
`user` < `publisher` < `moderator` < `admin`. A publisher uploads with Ghost Manager; new mods and new versions go to **review**; a moderator/admin approves (`POST /admin/mods/{id}/approve`). Until approved, the public only sees the previously approved version. Moderators/admins publish immediately.

## Build the Windows installers (`Ghost-Manager-Setup.exe` for publishers, `Ghost-Owner-Setup.exe` for the owner)
```powershell
dotnet publish src/Ghost.Manager -c Release -r win-x64 --self-contained true -p:Edition=Publisher -o dist/manager
# delete src/Ghost.Manager/obj and bin before switching edition
dotnet publish src/Ghost.Manager -c Release -r win-x64 --self-contained true -p:Edition=Owner -o dist/owner
ISCC.exe /DAppVersion=1.1.0 /DEdition=Publisher installer\Ghost-Manager.iss   # -> dist\Ghost-Manager-Setup.exe
ISCC.exe /DAppVersion=1.1.0 /DEdition=Owner     installer\Ghost-Manager.iss   # -> dist\Ghost-Owner-Setup.exe
```
The two editions have different AppIds, can be installed side by side, and keep separate settings (`%APPDATA%\GhostManager` / `%APPDATA%\GhostOwner`). Give publishers only the Manager installer; keep the Owner one to yourself.
ISCC comes from Inno Setup (we used the `Tools.InnoSetup` NuGet package). Installer: setup wizard (EN/AR), choose install folder, desktop shortcut (task), Start Menu shortcut, uninstaller (Apps & Features), per-machine or per-user. **Update:** build a new version with a higher `/DAppVersion` and run it over the old one — same `AppId`, so it upgrades in place and closes the running app. Tested: install, upgrade 1.0.0→1.0.1, uninstall (files, shortcuts and registry entry all removed). User data in `%APPDATA%\GhostManager` (settings, logs, encrypted AI key) is kept on uninstall on purpose.

## How a mod install works (the safety model)
A mod's manifest lists `{source in package → target path on console}` and optionally `dlcName`. Enforced both by Ghost Manager before upload and again by the server:
- targets must be absolute and inside an allowed root; `..`, relative paths and look-alike prefixes (`/data/orbx/gtaX`) are rejected;
- executable/script types (`.exe .dll .bat .ps1 .elf .prx …`) are refused, archives with such files or `../` entries are refused;
- every file's SHA-256 is checked on upload; downloads expose it in `X-Content-SHA256` and support `Range` for resume;
- `Ghost.Core.InstallTransaction` (used by any installer that applies a manifest): validate all steps → back up → write → edit dlclist → on any failure restore everything. Overwriting needs explicit user consent. `DlcListEditor.AddEntry` inserts one `<Item>dlcpacks:/name/</Item>` into the user's own `dlclist.xml`, keeps all other entries, skips duplicates, validates XML — it never replaces the file.

## AI YoungBoy
Lives in Ghost Manager (Windows). Gemini API key is stored with Windows DPAPI (current user only), sent in an HTTP header, never in URLs or logs. The assistant can only read inside one folder you grant; tools: list/read files, validate XML, find duplicate dlclist entries, read install logs, find file conflicts, check recorded files exist. It **cannot write directly**: fixes are `propose_*` then `apply_proposal`, which shows you a dialog, creates a backup first, and can be undone with `restore_backup`. Tests prove: no escape from the folder, no write without approval, backup + restore, loop limit, key not leaked in errors.

## PS4 status (honest)
`ps4/Ghost-Library.pkg` **is built** (OpenOrbis v0.5.4 in WSL Ubuntu, ~6.6 MB, compiles and links cleanly), but **I could not run it**: that needs a jailbroken PS4. Treat it as *compile- and package-verified only*. What that means:

- Verified (natively, 72 checks under ASan/UBSan, `ps4/run-tests.sh`): the install engine in `ps4/ghost_library/ghost_library/core.cpp` - SHA-256, JSON, install-path policy, blocked extensions, `dlclist.xml` insert-only editing, zip extraction, transactional install with rollback, overwrite refusal, compatibility check, settings.
- NOT verified: the UI layout/text positions, DualShock input, `sceHttp` networking, file writes on the console. Expect to adjust things after the first real run. Logs go to `/data/ghost/ghost.log`.
- UI is 1080p framebuffer: first-run GTA V setup (US/EU, CUSA, update, folder from the server's allowed roots), categories (L1/R1), type filter (Square), sort (Triangle), favorites (L3), detail page with compatibility block/warn, download with resume, SHA-256 verify, transactional install.
- Latin/ASCII text only (no Arabic shaping on PS4). No text entry on PS4 v1, so login, ratings, comments and publishing are done in Ghost Manager.
- The server address is baked in at build time and can be changed in `/data/ghost/settings.cfg` (`server=`). Credits: Discord `go-st` (shown in the apps; it is not a server address).
- Downloads use plain HTTP unless your server has a valid TLS certificate; certificate errors are not ignored (an opt-in `GHOST_INSECURE_TLS` define exists for self-signed test servers only).

Build it yourself (WSL Ubuntu + OpenOrbis in `/opt/OpenOrbis/OpenOrbis/PS4Toolchain`, libssl1.1 in `/opt/ssl11/root` for PkgTool):

    wsl -d Ubuntu -u root -- bash /mnt/c/gl/ps4/build-pkg.sh http://YOUR-SERVER:5080

Without an argument the app points at `http://127.0.0.1:5080`, which is useless on a console: **rebuild with your real server URL** (or edit `settings.cfg`).
- Ghost Manager UI: verified launching, login against a live server and the dashboard; the publish form's logic is covered through the client/backend tests, but was not clicked through by hand.
- The AI works on a local copy/mounted folder of the console files (for example from FTP), not directly on the PS4.
- Backend uses SQLite — fine for a community library; move to PostgreSQL if traffic grows.


## GitHub Actions
`.github/workflows/build.yml` runs the tests and builds the server zip and both installers on `windows-latest`, and the PS4 PKG on `ubuntu-22.04` (set the repository variable `GHOST_SERVER` to your server URL). First run on 2026-12-27: both jobs (Windows tests + installers, PS4 native tests + PKG) passed.

## AI help (PS4)
When an install fails the console app can ask "AI YoungBoy". The console never holds a Gemini key: it calls `POST /ai/help` on your server, which uses `Ghost__GeminiKey` (optional; without it the endpoint answers 503). Limits: 6 requests/min per IP and `Ghost__AiDailyLimit` (default 300) per day. Not tested on a real console.

## Mods straight from GitHub (no server)
The PS4 app reads its mods from **GitHub itself** by default. The list is `catalog.json`, an asset of the release tagged `catalog` (`https://github.com/<repo>/releases/download/catalog/catalog.json`); each mod zip is an asset of the release tagged `mods` (max 2 GB each). To publish: use Ghost Manager (**Publish to GitHub (no server)**) or upload the files to those two releases yourself, with a GitHub token with write access to the repository (kept encrypted on your PC) and press Publish. GitHub decides who may publish: add people as collaborators on the repository. The console checks every zip's SHA-256 before installing, exactly as with the server. Two people publishing at the same second can overwrite each other's catalog entry (last writer wins): publish one at a time. Not shown in GitHub mode: ratings, download counts and AI YoungBoy (they need the Ghost server; set `source=server` in `/data/ghost/settings.cfg` to use the server instead). Not yet tested on a real console: GitHub download links redirect to another host, which the console's network library must follow and trust.

