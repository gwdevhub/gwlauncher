# Interface startup and recovery

Tracking issue: https://github.com/gwdevhub/gwlauncher/issues/264

## Failure contract

- The Windows window stays hidden until the frontend has mounted its first view and acknowledged readiness.
- A 30-second native startup watchdog covers environment/controller creation, navigation, and frontend initialization. Startup/read bridge requests have a 15-second deadline; launch, update, and interactive requests do not inherit that deadline.
- A separate Windows watchdog runs independently of the UI pump during loader/configuration startup. If initial synchronous settings/account-file I/O stalls for 30 seconds, it shows the blocked startup stage in a native diagnostic and offers acknowledgment followed by process exit. Time spent reading an existing startup error/runtime-installation dialog does not count. It does not attempt to retry an operation still blocked in the original thread.
- Native creation, navigation, messaging, script, and process failures open a Windows Retry/Cancel dialog. Ctrl+C copies its full diagnostic text. Retry creates a fresh WebView, invalidates its old callbacks/replies, and restores the latest progress snapshot. Cancel exits the launcher. Running jobs are not restarted by Retry.
- Uncaught frontend errors use that native path too. The frontend also has an initialization-error screen. If JavaScript cannot execute at all, the native watchdog remains responsible for reporting failure.
- Account loading has distinct loading, failure, and successfully empty states. A failed refresh retains existing rows; a later successful refresh can change the account count.
- Account-file reloads run on workers. Mutations are blocked during reload and after an account-file read failure. Retry rereads the file without discarding the last successfully loaded rows on failure.
- Process scans run on workers. Rows use cached status immediately. One scan runs at a time; a scan exceeding 15 seconds shows a stale-status warning.
- The single account list uses one namespace-private cache and reload gate, rather than per-window cache ownership in `AppState`. Editor requests reuse the same account-list data. The cache survives hiding/recreating the list's WebView.
- Account replies use fallback icons immediately; on-demand path icons are a separate feature PR.
- Unexpected worker/COM callback exceptions and UI dispatch failures produce native errors. Fatal internal errors require restarting rather than leaving an incomplete operation silently pending.

## WebView2 discovery and loader installation

- Modlist write verification is specific to `modlist.txt`; it is not a general disk-write wrapper. The Windows loader installer separately closes and reads back the staged DLL, then reads back the installed DLL after replacement. It retries up to three times with a 200 ms delay and reports the failed operation and path. An existing byte-identical DLL needs no write. The windowing library sees that matching DLL and skips its own extraction.
- A launcher preflight runs before the windowing library's generic runtime check. Loader load failures retain the Windows error code and description; missing exports name the function. Runtime discovery failures retain the HRESULT, including successful calls that unexpectedly return no version string.
- Discovery errors include applicable environment/registry overrides and evidence of an existing Evergreen installation (machine/current-user registration and runtime files in the standard Program Files/LocalAppData locations). These are diagnostic clues, not proof that the installation works. An installation under another user's account cannot be reliably diagnosed from the current account; the missing-runtime advice explains the per-user distinction.
- No `WEBVIEW2_BROWSER_EXECUTABLE_FOLDER` variable is needed for a normal Evergreen installation. The official loader already searches machine-wide and current-user installations. Explicit overrides also affect environment creation and take precedence over a supplied browser path. Searching directories to select a replacement runtime would mask configuration errors and depend on Evergreen's changing version directories, so the extra location checks only inform repair advice; they do not select a runtime or change overrides.
- The effective profile directory (including an override) is created before window startup, with directory errors reported directly. Later environment/controller HRESULTs receive Windows descriptions and advice for permissions, file collisions, disk space, conflicting profile options, unsupported runtimes, missing/uninstalled runtimes, invalid binaries, and COM initialization. A generic initialization failure can suggest a blocked subprocess or damaged profile, but cannot distinguish those causes conclusively.

Microsoft documents discovery order, override precedence, and initialization HRESULTs in the [WebView2 Win32 globals reference](https://learn.microsoft.com/en-us/microsoft-edge/webview2/reference/win32/webview2-idl#createcorewebview2environmentwithoptions).

## Windows verification matrix

Run these against a separately requested Windows build. Fault injection requires a debugger or a local instrumented build; do not introduce faults into a user's live account file. Use a disposable copy of the configuration.

| Fault / action | Expected result |
| --- | --- |
| Start with a missing or different loader DLL in a writable launcher folder | Staged and final DLL contents match the embedded resource before loading; the next normal start does not rewrite it |
| Deny staged writes, hold the old loader open, or alter/quarantine staged/final DLL bytes | Three bounded installation attempts, then an error naming the path and failed write/verification/replacement; no runtime-download prompt |
| Make Windows reject the loader or simulate a missing export | Windows load error code/description or the missing export's name; advice refers to the launcher DLL rather than an absent runtime |
| Return an unexpected version-query failure, success with null/empty version, or failure with an allocated string | HRESULT is retained; no unconditional claim that WebView2 is absent; returned strings and loader handles are released |
| Set a stale browser-folder override, including a matching HKLM/HKCU app-specific or wildcard policy | Discovery error identifies the relevant override; no silent runtime-selection fallback or configuration changes |
| Leave runtime files/registration present but make discovery fail | Error reports installation evidence and recommends repair instead of saying the runtime isn't installed |
| No runtime available to the current user, including runtime installed only for another account | Instructions explain per-user/all-user installation and that opening the download link is not installation; the startup watchdog pauses while the prompt is open |
| Put a file at the effective profile-directory path, or deny directory creation | Error names the effective profile path and filesystem failure before the interface opens |
| Return access-denied, disk-full, invalid-state, unsupported-path, missing-runtime, bad-image, or COM HRESULTs during environment/controller creation | Retry/Cancel preserves the original operation and HRESULT, adds Windows text and specific recovery advice, and includes the profile path and relevant overrides |
| Block loader initialization or initial settings/account-file reading before the UI pump starts | Independent watchdog displays the startup stage after 30 seconds; acknowledging the native diagnostic exits the blocked launcher |
| Reject the first `accounts` reply; allow the next poll to succeed | Visible error followed by populated rows, regardless of account count |
| Delay `accounts` past 15 seconds or drop its reply | Read timeout and Retry, never the successful-empty UI |
| Add/remove accounts while the list is open | Next successful refresh reflects the new count |
| Leave the view while a read is pending | Its eventual reply does not update the new view |
| Corrupt/unreadable Accounts.json at startup, then repair and Retry | Error explains the read failure; saving is blocked until reread succeeds |
| Fail an explicit reload after a successful load | Previously displayed rows remain; file mutations are blocked; Retry can recover |
| Delay a reload indefinitely | Native UI remains responsive; request timeout/reload warning is visible; no second reload or account save runs concurrently |
| Slow/unavailable executable path, multiple distinct executables, changed executable timestamp | Names and fallback icons render immediately; icon requests cannot hold up account replies; explicit refresh picks up changed icons |
| Return an immediate failing HRESULT from environment/controller creation or navigation | Native error identifies the operation and HRESULT; Retry uses a new instance |
| Return failed navigation completion | Native error includes WebView2 web error status; failed page is not marked ready |
| Drop a startup reply, break the frontend before mounting, or prevent the ready handshake | Frontend error or native watchdog gives an actionable failure within the configured deadline |
| Terminate/hang the renderer after startup | Native recovery dialog; Retry recreates the interface |
| Throw inside a host-delivered JavaScript event or fail ExecuteScript | Native message-delivery error instead of a silently lost reply |
| Unload/destroy a window while creation or a long-running reply is outstanding | Old callbacks do not access its native state or deliver to a replacement page |
| Fail/retry a progress window while its job pauses, finishes, or fails | Recreated page restores current controls/result without restarting the job |
| Complete background work while a native dialog is open | UI tasks still dispatch through the message-only window |
| Fail UI task posting or throw an uncaught worker/COM callback exception | Visible fatal diagnostic, followed by exit/restart guidance |
| Run a launch/update longer than 15 seconds | No short read-request timeout is imposed on the operation |
| Repeat open/hide/cooldown/reopen and native Retry cycles | No accumulation of caller-owned COM handler references or stale callbacks |

Also verify ordinary startup, encrypted-file unlock, tray mode, quick launch, account editing, reordering, and Linux window startup. Static type checks do not substitute for these platform checks.
