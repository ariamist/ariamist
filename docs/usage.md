# Using Ariamist

[Overview](../README.md) · [Build guide](build.md) · [Desktop updates](updates.md)

## Model Configuration

By default, Ariamist starts with a local echo `ModelProvider` so you can verify the `AgentRuntime` and `AgentChat` UI without credentials.

You can also register an OpenAI-compatible Chat Completions endpoint from the environment. On an existing profile, select the new model from **Settings** or **Next** after launch. The environment key stays in the process.

```bash
export ARIAMIST_API_KEY="your-api-key"
export ARIAMIST_MODEL="gpt-4o-mini"
# Optional (defaults to https://api.openai.com/v1)
export ARIAMIST_BASE_URL="https://api.openai.com/v1"
huxerui run linux
```

On Linux, `ariamist_tests live-probe` runs the same short Chat Completions connection test with an explicit HTTPS endpoint and process-only credentials supplied through the three environment variables above. It is opt-in and excluded from CTest. It prints a chunk count or an error category. Keep credentials out of shell history and project files.

## Chat links and images

Click an HTTP or HTTPS URL in the main chat to open a **Browser** tab. Click a workspace path such as `src/main.cpp:42`, `root1/README.md` or a Markdown link to open a **Files** tab. Line numbers are removed when opening the file. The file browser uses the currently authorized project directory. Paths outside it cannot be opened from a message.

Right-click a reference to copy the link or absolute path, or to choose where to open it. External opening uses the default system application when supported and is limited to web links and recognized document, source and media types. Drag to select text as usual.

Both participants can use Markdown such as `![Screenshot](screenshots/main.png)`. Local PNG and JPEG images appear inline with folder access. Click to inspect the image in **Files**. Remote images open in **Browser** on click so reading the conversation does not send requests to third parties. A Markdown picture is a display reference. To send image pixels to a vision model, attach the image as described under [Image attachments](#image-attachments).

## File previews

Open **Files** in the right sidebar after granting access to a desktop workspace. Open a PNG, JPEG, GIF, WebP or SVG image and use the wheel or the zoom buttons. Drag to pan. Double-click to switch between fitting the image and viewing it at original size. **Source** and **Preview** switch between code and the rendered SVG or static HTML. HTML previews disable document scripts and external assets. Audio and video playback depends on the WebView's installed codecs.

PDF and PPTX previews have page controls. DOCX text adapts to the sidebar width, and XLSX workbooks have sheet tabs. The sidebar preview is read-only. Use unencrypted Open XML files and convert legacy DOC, XLS or PPT files first.

Previews read an authorized local snapshot. The size limits are 4 MiB for SVG and HTML, 16 MiB for other images, 32 MiB for Office and 64 MiB for PDF, audio and video. Text and Markdown retain the 64 KiB limit. Opening a preview does not attach the file to a message or extend the model's tool permissions.

### Edit Office files

On desktop, open **Files** in an authorized folder. Use **+** in the directory toolbar to create a Word document, Excel workbook or PowerPoint presentation. Open an existing file and choose **Edit** to work in a larger editor. Use **Undo** and **Redo** before saving. Saving a spreadsheet also commits the current cell, even if you have not pressed Enter. **Save** closes the editor and refreshes the preview. Changing the name saves a copy in the same directory and never replaces a file with that name. Save a copy first for complex layouts, embedded objects or features that may change when Lib-Office rewrites a file.

A tool-capable agent can use `read` to extract numbered paragraphs and tables, cells and formulas, or slides and speaker notes. Large results include an offset for the next page. The model receives extracted content when it reads a file. With edit access, it can use `write_office` to append or replace paragraphs, add sheets, set cells or formulas, and add or update slides and notes. Writes follow the session’s file approval setting. Existing files require the version returned by a read. If the file changed, reread it before editing. Office writes have no chat undo.

For example, ask “Create a workbook named budget.xlsx with rows for rent, supplies and travel, and a SUM formula for the total.” You can then open it in **Files** and fill in the amounts.

## Windows setup

Setup follows the Windows light or dark theme. The title bar shows the current step. For an older installation, **Update** uses the registered installation folder when there is a single match. Check the folder and desktop shortcut options before continuing. For the same version, choose **Repair** or **Uninstall**. Setup blocks downgrades.

Save your work before upgrading, repairing or uninstalling Ariamist. If setup lists a running copy, choose **Close apps** or quit from the tray and select **Retry**. If the app is still running after five seconds, **Force close** can discard unsaved work. You can cancel instead. When upgrading from a version that did not register its installation folder, quit Ariamist manually first.

## Recovering a desktop window

If you see **Unable to display this window**, choose **Show details** to inspect the failed operation and **Copy error** to copy the report. It includes the application version, the active conversation ID and the latest known store revision and commit when available. Review the report before sharing it.

If reopening the last conversation repeatedly triggers the error, choose **Skip this conversation on next start**, wait for confirmation, then quit and restart Ariamist. The app opens another conversation or starts a new one. The skipped chat stays in the sidebar. You can open it again after updating. This option only affects automatic selection. It cannot repair a database that fails to open.

Ariamist writes local diagnostics to `%LOCALAPPDATA%\ariamist\logs` on Windows and to `logs` in the application data directory on Linux and macOS. The main file `ariamist.log` rotates at 5 MiB and retains two older files. It records startup, session actions, commit metadata, event ranges and UI failures. The app omits command arguments, conversation content and request bodies from transaction logs, and filters common credential patterns in exception text. The most recent fatal exception may also leave `terminate.log` or, on Windows, `seh.log`. These reports stay on your device.

## Sessions and settings

Hover over the ring in the main composer to see the estimated input tokens in the latest request. For configured providers, the ring shows the input budget used by automatic compaction. An unknown window uses 131,072 tokens as a reference. Set a smaller actual limit in the model row if needed.

Turn on **Settings → General → Task notifications** to receive a local alert when a task completes successfully while Ariamist is in the background. This is off by default. Grant notification access when prompted. Alerts contain only the app name and a completion message. Canceled and failed tasks are silent.

The app or browser tab must still be running. Mobile systems may suspend background work. Linux requires a desktop notification service on the session bus. Web requires a secure origin and browser support for page notifications. No push server is involved.

On desktop, **Minimize** keeps the window in the taskbar or Dock. By default, **Close** hides it to the tray. Choose **Settings → General → When closing window → Quit Ariamist** to exit on close. If the tray is disabled or unavailable, closing the window always quits Ariamist.

Right-click the desktop tray icon to show Ariamist, start a new chat or quit. On Windows and macOS, the menu follows the app's light or dark appearance. On Windows, the app icon keeps its original colors and the action icons match the menu text. High contrast mode uses the system menu. On Linux, the desktop panel draws the menu using its own theme.

To get a different answer after a reply finishes, send a follow-up with the changes you want. **Retry** is available for eligible failed requests.

In **Settings → General → Follow-up send mode**, choose **Send now** to add instructions to a running task or **Queue** to wait for it to finish. This preference applies to both main and side chats. You can still send an individual queued message early or withdraw it.

A single queued message reserves an empty space for the handle to keep the text aligned. When two or more messages are waiting, drag the six-dot handle on the left onto another message. The highlighted row marks the new position. Release outside the queue to cancel. You can also click or tap the handle and choose **Move up** or **Move down**. Moving a message keeps its attachments and original model selection. The running task continues unchanged.

In **Settings → Terminal** on desktop, choose the shell for agent commands. The menu shows shell names. Ariamist saves the full executable path.

On narrow screens and phones, swipe inward from the left edge for conversations or the right edge for tools. Swipe inward from the opposite edge to return to the chat. The buttons in the top corners also switch panels. Your draft stays in the chat. The settings page uses its own back button.

On a phone, open conversations and type in the search field at the top. Results include matching chat titles, project paths and text in the current conversation. Tap a result to open the chat or clear the field to return to the list.

Use **Sidebar** to show or hide the chat list. Select a chat to switch. The row menu provides rename, archive, unarchive and delete actions. Deletion requires confirmation. Drafts stay in memory while you switch between chats.

In a native build, select text in a message and choose **Quote** or **Side chat**. Side chats use a separate assistant without tools and follow the session model. Their messages stay out of the sidebar and disappear on restart. AgentKit registers assistants at startup, so text selection actions for a newly added model require one restart. Normal chat works immediately. The **Details** panel on the right hosts **Side chat**, **Context**, **Terminal**, **Browser** and **Files** as tabs. Choose **New tab** to add any of these types; each tab keeps its own state while open, and **×** closes it. **Terminal** opens a local shell where desktop shells are available. **Browser** uses the platform web engine with back, forward, reload and an address field. **Files** browses the session's granted folder and previews UTF-8 text in a read-only code editor or renders Markdown; it needs read access to the folder.

Native builds use `ariamist.sqlite3` in the application data directory. AgentKit owns its session records. The host stores model versions, credential references, the last session, model preferences and appearance separately. An existing version-zero database is backed up before migration. Startup errors expose **Retry** and never silently create a replacement history. Web uses a browser-local profile in IndexedDB and retains API keys only in page memory. Re-enter the key after reloading. Keep sensitive text out of prompts, filenames and endpoint URLs.

Choose a model in the composer. A manual model or reasoning selection updates the current chat, its project (if any) and the last choice across projects. Each model has a separate effort preference, including models with the same name from different providers. Opening history or moving a chat leaves both shared choices unchanged.

- Existing chats restore their own selections. When a model is removed or disabled, select a replacement before continuing.
- New project chats try the project's last choice, then the global choice. Chats outside projects start with the global choice. If neither is available, Ariamist tries a configured model and falls back to local Echo when no AI connection is available. Use **Add provider** to configure one.
- Forks and new side chats inherit the source selection. Rewinding keeps the current selection. A new agent preset conversation starts with its configured model.
- On upgrade the previous default becomes the initial global choice. Existing session preferences remain in place.

Open the combined model and reasoning control at the bottom of the composer. Hover over a provider or tap its name to open a submenu of its enabled models. Hovering over a different provider switches submenus. Move back to another control in the main menu or leave both menus to dismiss the submenu without changing models. Choosing a model closes the submenu and keeps the reasoning controls open. **Show flat list** puts all models in a single list and adds provider labels for duplicate IDs. **Group by provider** restores the provider submenus. The app remembers the layout across restarts.

### Sending a prompt from a side chat

In the right sidebar, ask a side chat with a tool-capable model to send a specific prompt to its main chat. The `send_to_main` tool shows the target and exact text for approval every time, even with automatic approvals enabled. Approval starts a new turn using the main chat’s model and permissions and can incur provider charges. The main draft stays intact. The side chat receives delivery status only.

The main chat must be active and idle, and its model binding must still match the side chat. Denying the request or switching to another chat before approval prevents delivery. The tool cannot choose another destination, read the main history or transfer attachments. Temporary questions opened from a text selection still use the separate selection assistant.

### Sidebar preferences and usage

Use the title bar buttons in chat to show or hide each sidebar. The left sidebar visibility and width are shared across the app. Each conversation remembers its own right sidebar visibility, width, tab order and selected tab. Within the same process, each side chat tab keeps its conversation and draft while the sidebar is hidden or you switch sessions. Closing the tab, switching its model or quitting the app clears that temporary chat. On restart, tabs reopen without browser URLs, local file paths or live terminal processes. The settings page has its own navigation and hides both sidebar toggles.

Open **Settings → Usage** for totals and a breakdown by model version. The report reads local AgentKit sessions, including archived ones, and counts each run ID once. Refresh to include recent activity.

The daily chart shows model and tool calls or input and output tokens over the last 7 or 30 local calendar days, including today. Runs without a start time still count toward all-time totals. The ring shows the share of runs by model version across the full history. When there are more than five versions, it groups all but the four most used under Other models. The detailed list includes every version.

Empty side chats, deleted sessions and external cloud tasks are excluded. Token counts depend on provider reporting and may understate actual billing.

### Organize conversations

In tree view, drag a chat above or below another chat to set its position. Drop on a project name to join it or on the standalone chats heading to leave a project. On narrow screens, hold for 350 ms before dragging. Leaving a project requires confirmation and disconnects project permissions. Recent and title sorting keep their automatic order.

### Browser control

In **Settings → Browser control**, enable **Allow the agent to control the built-in browser** to let a tool-capable model in the main chat request browser actions. This is off by default. You can always browse manually. External browsers and file previews are outside the scope of this setting.

Ask the agent to open an HTTP or HTTPS URL in a new sidebar tab. For an existing page, select its **Browser** tab and keep it visible beside the chat. The agent can request page text, scroll, go back or forward, and reload. Each action requires approval, even with automatic file or command approvals enabled. Switching the page while approval is pending invalidates that request.

Review the site before approving a read. Text from the current viewport is shared with the model and may include personal information. A page can display sensitive information outside form fields. Disabling control prevents new actions but does not erase earlier messages or tool results.

### Computer use

On a desktop, select a model with tool calling in the main chat. When the chat is idle, open **Settings → Computer use** and select **Authorize this chat**. Close private windows first. Each action runs without another confirmation, including actions in apps outside your project folders. Keep the desktop under supervision.

- **Accessibility** lets the model inspect control names, press buttons and fill editable fields in the active application. Support depends on what the app exposes to the OS. The tool skips controls identified as password fields. Control labels and tool arguments can remain in chat history.
- **Allow screenshots and pointer control** also enables clicks, scrolling, text input and navigation keys. Enable image input for the model first. Screenshots can include sensitive information. Ariamist sends each requested screenshot to the model once, resized to at most 1440 pixels on its longest side. The provider can retain the request.
- On Wayland, choose one monitor in the system sharing dialog. X11 uses the root display. Windows and macOS use the primary display. macOS may ask for Accessibility and Screen Recording access. Reauthorize after granting permissions.

Return to the chat, describe the task and switch to the target application within 15 seconds of the prompt. Leave Ariamist visible. **Stop control** in the top bar revokes access, including while waiting for authorization. Switching chats or models, minimizing or quitting also ends access. When the system tray is enabled, its menu also offers **Stop control**. On desktops supporting non-activating windows that stay on top, switching to another app brings up a floating stop button. Grants are never restored on launch or shared with scheduled runs, delegated agents or LAN controllers. Stopping cannot undo completed actions or retract data already sent.

### Connections

Open **Settings → Connections**. On desktop, add or edit an SSH destination (host, optional user and port) or a WSL distribution installed on Windows. **Connect** opens a terminal tab in the active chat. The terminal menu uses the same saved entries. SSH uses the system client and prompts in the terminal. Do not put passwords or private keys in these fields. A terminal connection does not change the agent’s workspace or shell.

To use a phone or another computer as a controller, run the native Ariamist app on both devices on the same LAN.

1. On the desktop, open the chat to share and select **Ask before changes** in the approval menu. Under **Allow control of this device**, confirm the chat and the private IPv4 address on your LAN. By default only this chat is shared. Optionally allow the controller to browse up to 50 loaded open chats, switch the computer to one of them and start new chats. Create an invitation and keep the QR code and invitation text private. Leave this page open during pairing.
2. Within five minutes, open **Control another device** in Ariamist on the phone, select **Scan QR code**, allow camera access and scan the computer’s QR code. The app reads the code locally and starts pairing automatically. Alternatively, paste the full invitation and select **Connect**. Compare the device IDs on both screens. Accept on the computer only if they match.
3. Keep the controller on the Connections page. It can read up to 16 recent user and assistant text messages (32 KiB total) and send text up to 8 KiB at a time. Messages use the computer’s selected model and may incur provider charges. On the computer, return to the chat to handle tool approvals and agent questions. Messages and replies may contain private information.
4. Select **Disconnect** on either device to stop sharing. Switching chats locally on the computer or enabling automatic approvals also ends sharing. The invitation and device identities are temporary. Clear the invitation from your clipboard after use.

Sharing starts off. Ariamist uses a paired TLS connection to the selected local address and a temporary port. No account or relay service is required. If pairing fails, check the LAN address, local network permission, firewall and Wi-Fi client isolation. The remote chat picker is available only when explicitly enabled before pairing. Desktop input, terminal tabs, approval controls and raw tool results stay on the host.

### Ami

Choose **Ami** in the left sidebar to open a separate chat. Ami only uses A2A. If you have no connections, select **Connect Ami** and enter an A2A 1.0 service origin or public Agent Card URL. Verify the same-origin JSON-RPC endpoint, enter a Bearer token if needed, and return to Ami.

Select a service and press Enter to send a message or Shift+Enter for a new line. Use **New chat** to start a separate conversation and **Chat history** to return to an earlier one on that service. You can answer follow-up questions, check progress and request cancellation. Only the current message and remote conversation or task identifiers are sent. Your local chats and files stay on this device. The app saves service names and endpoints. Tokens, drafts and Ami chat history are cleared on exit. Remote work can continue. See the [protocol guide](cloud-agent.md) and [local demo](../examples/cloud_agent.py).

### Scheduled tasks

Open **Settings → Scheduled tasks → New scheduled task**. Choose a conversation, enter the prompt, and set the first local date and time. Leave the repeat interval blank for one run or enter a whole number of minutes. For example, 60 repeats hourly and 1440 repeats every 24 hours. Repeats use elapsed time, so the local hour may shift across daylight-saving changes.

Keep the app running. The scheduler waits for an idle conversation, including any pending approvals or queued messages, and uses that conversation’s saved model and permissions. It leaves your foreground conversation in place. Scheduled prompts can incur provider charges. They are stored with local settings, so keep secrets out of them.

A missed schedule runs once when the app resumes. Repeating tasks then return to their original cadence. You can edit, pause, resume or delete tasks in settings. **Sent** means the prompt was accepted. Open the conversation to see the result or handle approvals. An unavailable conversation, disabled model or rejected send pauses delivery. If the application stops during dispatch, the occurrence remains unconfirmed and is not replayed automatically.

### Model providers

In **Settings → Model providers**, select an account in the second sidebar to edit it directly. Choose **Add provider** to start a new account. Narrow screens use a picker above the form. Valid changes save after a 750 ms pause. Navigating away also saves pending changes. Incomplete drafts prompt you to keep editing or discard changes. If saving fails, the editor stays open.

Search the cards by provider name or endpoint. Pick a preset or choose **Custom**, check the protocol, base URL and Chat dialect, then enter one API key for the account. The password field masks the saved key. The eye button toggles visibility without changing the key. If the key is unavailable on this device, enter it again. Edit the provider name at the top of the form. Each saved account displays a permanent, copyable provider ID. Renaming it leaves model revisions and workspace permissions intact. Accounts with the same name or address stay separate. Each existing credential becomes a separate provider on upgrade.

Each model has its own row. Enter an ID and press Enter or **+**, add a suggested ID, or use **Fetch models** to filter and select multiple IDs. Suggestions are examples and may require a different plan. Pasting comma-separated IDs also works. Leaving the editor saves the complete list, including pending IDs.

Use the switch on a model row to show or hide that model in the chat picker. Changes to existing switches take effect immediately. New models start enabled and their switch states are saved with the provider. Disabling a model keeps its configuration.

Use the plug icon on a model row to test just that model with its current settings. The result appears under the row. Click the icon again during the test to cancel. The test sends a short `Reply with OK.` prompt without chat history and can incur a charge.

Selecting a template, editing settings or checking quota leaves the chat’s provider selection unchanged.

**Fetch models** tries the base URL with `/models` and common `/v1/models` paths. A pasted endpoint such as `/v1/chat/completions` is normalized to its API base. **Check quota** makes an on-demand request. Supported formats include numeric balances, currency buckets, credits minus usage, and remaining percentages for GLM Coding Plan, MiniMax, Kimi Code and OpenCode Go. A missing or incompatible API leaves the result unknown. Time windows, units and account scope depend on the provider.

In **Custom API settings**, override either URL with an absolute path or a full URL on the same origin. Use HTTPS or loopback HTTP without credentials, query parameters or fragments. Requests stay on the same origin and do not follow redirects. Authentication follows the selected protocol except for known billing endpoints with dedicated key formats. Balance requests default to GET. To send POST with an empty JSON object, specify a balance URL and enable POST. A dotted field such as `data.remaining` or `wallets.0.balance` can select a numeric result. These requests send no conversation content.

The [provider catalog notes](provider-catalog.md) cover the source versions, supported provider families and quota handling. Common examples follow. All endpoints and model names remain editable.

| Provider preset | Wire protocol | Chat dialect / provider tag | Default base URL |
| --- | --- | --- | --- |
| OpenAI | `chat-completions` | `OpenAI` (`openai`) | `https://api.openai.com/v1` |
| DeepSeek | `chat-completions` | `DeepSeek` (`deepseek`) | `https://api.deepseek.com` |
| GLM (`bigmodel.cn` or `z.ai`) | `chat-completions` | `GLM` (`zhipu`) | `https://open.bigmodel.cn/api/paas/v4` or `https://api.z.ai/api/paas/v4` |
| Anthropic Claude | `messages` | `anthropic` | `https://api.anthropic.com/v1` |
| Google Gemini | `generate-content` | `google` | `https://generativelanguage.googleapis.com/v1beta` |
| Gemini (OpenAI Chat) | `chat-completions` | `Gemini` (`google`) | `https://generativelanguage.googleapis.com/v1beta/openai` |
| Kimi (`moonshot.cn` or Global `moonshot.ai`) | `chat-completions` | `compatible` | `https://api.moonshot.cn/v1` or `https://api.moonshot.ai/v1` |
| OpenRouter / SiliconFlow / xAI / Mistral / Groq | `chat-completions` | `compatible` | `https://openrouter.ai/api/v1`, `https://api.siliconflow.cn/v1`, `https://api.x.ai/v1`, `https://api.mistral.ai/v1` or `https://api.groq.com/openai/v1` |
| Ollama (Local) | `chat-completions` | `compatible` | `http://127.0.0.1:11434/v1` (loopback HTTP allowed; enter any non-empty placeholder API key) |

The preset copies the name, protocol, Chat dialect and base URL once. Reopening a provider shows your saved settings directly. Changing the wire protocol resets the image-input toggles for all models on this provider.

The editor reads the stored key once on opening. Changing protocols and saving edits keep the current key in the field. Rotating a key keeps the provider ID and publishes new model revisions. Changing to a different server or proxy path requires re-entering the key.

For the official DeepSeek preset, switching to Anthropic Messages sets the base to `https://api.deepseek.com/anthropic/v1`. A pasted full `/anthropic/v1/messages` URL works too. Switching back to Chat Completions restores the official root. Custom proxy bases keep their own paths. Saved models on the official DeepSeek endpoint support tools over Chat Completions, Anthropic Messages and Responses. Existing models use these settings when loaded.

Before removing IDs or deleting a provider, check agent presets and resolve outstanding work. Removing saved models requires confirmation. Removal deletes all revisions for the removed IDs, including those needed to retry old requests. Credentials shared by remaining revisions stay available.

### Token limits

In the provider editor, expand a model ID to set its token limits and image support independently. New models start with blank limits and image input off. Set **Context window** to the combined input and output capacity and **Max output** to the maximum generated tokens per request. Use positive whole token counts, for example 65536 and 4096. Leave the output blank to use the adapter default. If no context window is specified or reported, Ariamist uses a 131,072-token estimate. With both values set, the input budget reserves the requested output space, so the output must be smaller than the window.

After subtracting the configured output allowance, Ariamist reserves another 10% of the remaining input space. AgentKit can reserve additional space for tools. When a request exceeds the input budget it shortens older tool output and tries to reuse an existing summary. The original messages stay in the conversation.

**Settings → General → Context compaction** controls automatic history summaries and the manual `/compact` command.

- **Smart hybrid** (default) removes repeated lines and prioritizes user requirements, decisions, errors and unfinished work. If substantive text would be lost, the current model summarizes the history.
- **Local only** extracts and, if necessary, shortens earlier text without a summary request. It can omit details. If the current input and reserved work leave no room for a summary, shorten the input or start a new chat.
- **Selected model** uses the current model for new history summaries.

Model summaries consume extra tokens and can require multiple requests for long conversations. Local extraction adds no model calls. Normal messages and their included context still count toward model usage. Switching modes affects future compaction and keeps existing summaries.

**Settings → General → Show context usage** controls the ring in the main and side chat composers. It is on by default. Hiding it leaves token estimates, model limits and automatic compaction unchanged.

The context meter and automatic compaction use the saved budget. Ariamist sends the output limit with each model request, including connection tests. The provider may enforce a smaller limit. Editing only these values or reasoning effort can reuse the saved credential. Changes create a new model revision for subsequent requests.

### Reasoning effort

Expand a model row in the provider editor to check the levels available in chat. **Fetch models** reads per-model lists such as `supported_reasoning_efforts`, `reasoning_efforts` and `capabilities.effort`. When the API supplies no information, the initial choices are **Off / Minimal**, **Low**, **Medium** and **High**. An explicit unsupported flag starts with no levels.

Type a custom value such as `xhigh` or `max` and press Enter or **+** to add a checked box. Values may contain up to 48 ASCII letters, digits, underscores or hyphens. Custom levels and unchecked choices are saved per model across catalog refreshes. Re-adding a level checks its existing box. Disabling the active level restores **Auto** when saved.

Open the model selector. The slider below the model list follows the current model and shows its saved level. Drag the slider to preview a level and release to save it, or click the track to jump to a level. Ctrl+T (⌘T on macOS) cycles through the enabled levels. Change or clear this binding in Keyboard shortcuts. The panel stays open as you switch models, change levels or regroup the list. Click outside or press Escape to close it. Add custom levels in the provider editor in Settings. **Auto** omits the field. Availability depends on the model and protocol. The Gemini GenerateContent adapter uppercases level names. **Test connection** uses the active effort. Local echo and environment models do not send an effort field.

Selecting an effort reuses a matching revision of the current provider configuration or creates one using the same credential. Each conversation keeps its own effort. Active and queued requests, retries and historical runs keep the model revision they started with. SQLite and browser profiles persist the choice.

| Protocol / dialect | Off / Minimal (`none`) | Low / Medium / High |
| --- | --- | --- |
| OpenAI Chat, Gemini Chat, Compatible | `reasoning_effort: "none"` | `reasoning_effort` = `"low"`, `"medium"` or `"high"` |
| DeepSeek Chat | `thinking.type: "disabled"`, `reasoning_effort: "none"` | `thinking.type: "enabled"`, `reasoning_effort` = selected level (DeepSeek maps `medium` to its `high` effort) |
| GLM Chat | `thinking.type: "disabled"` (no `reasoning_effort`) | `thinking.type: "enabled"`, `reasoning_effort` = `"low"` or `"high"`; **Medium** sends `"high"` because GLM accepts `low`/`high` across current levels |
| Anthropic Messages | `thinking: {"type": "disabled"}` | `output_config.effort` = `"low"`, `"medium"` or `"high"` (merged with structured `format` when set) |
| OpenAI Responses | `reasoning.effort: "none"` | `reasoning.effort` = selected level; preserves `reasoning.summary` and encrypted continuation fields |
| Gemini GenerateContent | `generationConfig.thinkingConfig.thinkingLevel: "MINIMAL"` | `thinkingLevel` = `"LOW"`, `"MEDIUM"` or `"HIGH"` |
| Gemini Interactions | `generation_config.thinking_level: "minimal"` | `generation_config.thinking_level` = `"low"`, `"medium"` or `"high"` |

If the model rejects a chosen effort, select **Auto** to omit the effort and thinking fields.

The OS vault stores API keys on supported systems. If saving fails, the app warns you and retains the key in memory until exit. After restarting, enter the key again on the chat screen. After an authentication failure, **Update key** applies to the failed revision for this process. Choose **Retry** explicitly to send the request again. On native targets, conversation text and endpoint metadata live in ordinary SQLite, so keep credentials out of prompts and URLs.

Ariamist shows recovery guidance in English or Chinese. A rate-limited model request may make two more attempts within the same run before publishing output. After an interrupted stream, check the partial answer before retrying. If a tool outcome is unknown, verify the original operation first.

## Subagents in ordinary chats

Select a saved model that supports tool calls. Ask it to analyze independent parts of a problem or review a draft. The model decides when to delegate. No preset, folder grant or restart is needed. Echo and text-only models cannot delegate.

The Analyst and Reviewer use the same model revision as the parent. Each receives its assigned text and any explicitly selected sources. They cannot call tools, read folders, contact MCP servers or delegate again. The result returns to the parent for synthesis. Each child has one model turn, a 32,768-token budget and a two-minute deadline, subject to the remaining parent budget. Up to two children run concurrently. Cancelling the parent stops its children. Delegation can incur additional model usage.

Open **+ → Agent activity** or use the entry in the context panel to see task text, status, usage and results. The activity stays with that conversation after restart.

## Agent presets

In **Settings → Model providers**, click the **Agent presets** icon in the header on a native build. Set the name, instructions, model, folder permissions, permitted delegates and per-task model and tool limits. Use a saved model with tool support for folder access or delegation. Restart to register new versions. Choose **Start chat**, or open a folder chat first and choose **Start in current folder** to create an independent conversation. Grant folder access separately in each chat. Select the agent name by the composer to inspect parent and child runs, approvals, usage and completion status.

Existing chats and delegate links keep their original preset version. The current model revision is resolved for new work. A model referenced by a preset cannot be deleted. Only one level of delegation is allowed, with up to two concurrent children. Delegates use the same model ID and a subset of the parent’s tools. Custom agents can read, search and optionally propose file creation, edits and reverts. They cannot use commands, skills or MCP. Folder permissions expire at exit. Reject pending edits from an earlier launch and request a fresh preview.

## Cross-chat collaboration

Create a recipient agent with **Allow text requests between chats** enabled. Create a second collaboration agent and select the recipient under **Allowed recipients**. Restart, start a chat with each role, then use **Collaboration** in the sending chat. Choose the destination chat, review the exact text and set a reply deadline of 1, 5 or 10 minutes. A quoted passage pre-fills the editable text. Sharing does not send history, files, attachments or tool permissions. A waiting request can be withdrawn before acceptance.

In the receiving chat, open **Collaboration** to check the source and deadline. **Accept** runs the recipient agent’s configured model with the shared text and the recipient chat’s own history. Use **Review reply** to edit and confirm the response or decline. Only confirmed text returns to the original request. The sender can check the status and request ID under **Collaboration**. Both conversations and held requests use the local profile. Stopping the sender’s wait does not cancel independent work that the recipient already accepted.

## Rewinding a conversation

Choose **Rewind to here** on a sent message when the chat is idle. After confirmation, that message and all later messages leave the current transcript. Edit the restored text and send it again in the same chat. The project, selected model, current grants and execution receipts stay with the chat. File edits are only reverted when you select that option. To keep both transcripts, use the fork action on an assistant reply.

## Projects and folders

In a desktop chat with no folder, a tool-capable model can see the available local tools marked as locked. A project name alone grants no access to files or commands. Click **Add workspace folder** above the composer and choose a directory you trust, or leave it untrusted and use **Allow access** to review the model and endpoint before granting access. An unassigned chat moves into a new project named after the folder. A chat in an empty project stays there. Both keep their history.

Folder access enables local file tools and supported command tools. Edits and commands follow the chat’s approval policy. For web search, connect an **MCP server** that provides search and approve its use in this chat. Opening the Browser tab alone does not give the model web access.

Linux uses the desktop FileChooser portal. On Wayland, Ariamist exports a temporary window handle to associate the chooser with the requesting window when the compositor supports it. X11 uses the native window ID. Selecting a folder still requires the usual workspace permission checks.

Hover anywhere on a sidebar row to reveal its actions, or use Tab to focus a button. Right-click a conversation, project, group or section heading to open its menu. You can also right-click a conversation in search results without switching chats. Right-click a tab in **Details** to add a tab or close the one you clicked. Buttons stay visible on Android, iOS and narrow Web screens.

Use **+** next to **Projects** to create a group or a project. Open a group’s **…** menu to add subgroups and projects. Choose **… → Edit project** on a project to change its name and folders. Changes take effect when you save.

On desktop, drag one or more local folders from your file manager into the **Source folders** box, or choose **Add** to browse. The list can also stay empty. Drag a row above or below another to reorder the folders, or click **×** to remove it from the draft. The first folder becomes the primary folder for new chats. It suggests a name when creating a project. Reordering preserves an existing project name and each chat’s selected folder. Removing a selected folder clears that selection and revokes its access in the project. Reordering or removing a row leaves the files on disk untouched.

When saving a project with multiple folders, check only the folders you trust for automatic read access. The others are still included and require separate permission. Use **Back** to edit the list before saving. When editing a project, only added folders need a trust decision. Retained folders keep their aliases and trust settings.

Drag a project or group to the top or bottom of another row to place it before or after that item. Drop on the center of a group to move inside it, or on the **Projects** heading to return to the top level. Nested projects and chats move with their parent. You can also use **Move to**, **Move up** and **Move down**.

**Collapse all** saves the collapsed state. Search shows matching branches temporarily. **Recent** lists the latest 50 matching chats with their project paths.

Use **+** on a project row to start a chat inside it. The **+** next to **Conversations** creates an unassigned chat. Use the chat menu to change its project. Finish active work and approvals first. Moving a chat keeps its ID, messages and receipts, and removes its old folder access. Removing a group promotes its direct children. Removing a project returns its chats to **Unassigned**. Neither operation deletes disk files. Archive and restore keep project membership.

On desktop, select **Add folder** in the project menu. Give each root a short alias such as `app` or `kit`. Aliases use ASCII letters, digits, hyphens and underscores. Overlapping roots are rejected. The star marks the primary folder for new chats. In **Edit project**, removing the first folder promotes the next one. **Locate again** requires the same physical directory. If the directory was replaced, remove the old link and add the new one explicitly.

Switch folders using the alias next to the path above the composer. **Allow access** applies to that folder, chat and model version. Grant access separately to each folder the model should use. Selecting a different folder keeps the other grants active. Revoke each one when finished. **Remove link** only affects the current project. **Forget folder** disconnects all references to that location. Reopening the app restores selections without restoring grants.

### Inspect Git changes

On desktop, open **+ → Changes** in the right sidebar for the current authorized folder. **Unstaged** compares working files with the index and includes untracked files. **Staged** compares the index with HEAD. A file can appear in both groups. If you opened a subfolder, the list stays inside that folder.

Select a file to read its diff. Use the back arrow to return to the list or refresh to pick up external edits. The panel also refreshes when reopened or when a run finishes. This view is read-only. Binary files have no text preview. Previews are limited to 1 MiB or 10,000 lines and stop at lines larger than 16 KiB.

### Answer an agent question

In the main chat, a model with tool calling enabled can use `ask_user` to pause a task for your input. A card above the composer shows one question at a time. A recommendation is a hint and leaves the choice to you.

- For a single choice, select an option or type your own answer. Typing replaces the selection.
- For multiple choices, select one or more options, add a note, or just type an answer.
- For a free-text question, enter your answer in the card.

Use **Next** and **Back** to review the group. **Skip** clears the current answer and moves on. **Submit** on the last question sends the answers together to the current model and resumes the task. Skipping the last question also submits the group. Skipped questions are marked explicitly. Answers never grant workspace permissions or approve tool execution. Avoid entering credentials in responses.

Each call can include up to six questions and eight options per question. The tool is available in regular and folder chats and eligible tool-enabled agent presets. Side chats, Echo, environment models and text-only providers do not offer it.

### Input history

With the main composer empty, press **↑** to recall the most recent message you sent in this chat. Press **↑** again for older messages and **↓** for newer ones. One more **↓** after the newest message clears the editor. Editing recalled text returns both keys to normal cursor movement until you clear the draft.

History uses the messages loaded in the current conversation. It recalls only your text, leaving attachments and selected skills alone. Browsing works with predictions turned off and makes no model requests.

### Inline predictions

In the main chat, type at the end of a draft and pause. Press **Tab** to insert a gray suggestion or **Esc** to dismiss it. Copying or sending the draft excludes the suggestion until you accept it. With no visible suggestion, Tab keeps its normal focus behavior.

Choose a mode in **Settings → General → Inline predictions**.

- **Local** (default) matches the end of your draft against your recent messages in this chat and common Chinese and English phrases. It uses no model tokens.
- **Selected model** sends the unsent draft to the selected provider after an 800 ms pause. Each request may cost tokens even if you ignore the result. It includes a completion instruction and up to 1,024 bytes of draft text, without chat history, attachments or tools. The output limit is at most 32 tokens. Predictions are separate from chat runs. The built-in Echo model uses local matching.
- **Off** disables both modes.

The composer skips slash commands, drafts over 1,024 UTF-8 bytes, active text selections and unfinished IME input. Accepted text is part of the normal message when you send it.

### Composer commands

Type `/` in the composer to list matching commands. Continue typing to filter the list, then click a match or press Enter. `/new` starts a new conversation, `/compact` summarizes earlier turns into a cached context summary for later model requests, `/goal <objective>` activates a goal and starts its Run, and `/settings` opens Settings. Selecting `/goal` completes the command text so you can enter the objective. Commands are handled locally and are not sent as chat messages.

For a task spanning repositories, include space-separated targets such as `@app/src/view.cpp @kit/src/config.cpp`. In tool calls, `folder` is the alias and `path` is relative to that root. With multiple grants the alias is mandatory except for search, which can query all granted roots. Check the alias, file version and diff before approving a change.

### Instructions by path

Use **Settings → Global instructions** and **… → Project instructions** for shared text. The folder selector’s **Rule sources** panel shows source paths, byte counts and skipped files. Enter targets and refresh to preview a specific task. User and project instructions are stored locally and sent to the selected model. Keep secrets out of them and repository rules.

For each authorized target, the app checks `AGENTS.md` from its root down to the containing directory. For example, `@app/src/ui/view.cpp` uses the root, `src` and `src/ui` files in that order. A deeper rule wins within its own subtree. Groups, siblings and parent directories outside the root contribute no rules. If a tool discovers a different path, the next model decision receives that path’s rules. A changed rule invalidates the previous approval preview. Request a new preview before retrying.

A source can contain up to 16,384 UTF-8 bytes, with 32,768 bytes total, at most 32 targets and 128 distinct candidate files per request. Missing files are skipped. Unsafe links, unreadable or malformed files and excess bytes block dependent edits. Repository instructions are added to the outgoing request without appending a chat message. They cannot authorize access or approve actions.

Click the title-bar logo to play a one-second transparent animation. The bundled clip has no audio track and uses the system’s reduced-motion preference.

## Desktop folder chats

Choose **New chat in folder** in the sidebar. Selecting a folder creates a separate chat and stores its location in the local profile. To share files, choose a saved model with tool support, select **Allow access**, then verify the model version, endpoint and directory. The connection test checks text streaming only. Echo, environment models, text-only adapters and side chats have no file tools.

Only grant access to folders without secrets. During a grant the model can request multiple files by relative path without further prompts. Each file must be regular UTF-8 text of at most 64 KiB. Symbolic links, files with multiple hard links and mount crossings are rejected. The adapters have different system requirements.

- Linux requires `openat2` and filesystem support for `statx` birth times.
- macOS checks each component from the selected directory using `openat` and refuses files with extended attributes, special flags or ACLs for editing.
- Windows uses local fixed drives and UTF-16 file APIs. Network shares, reparse points, device names, alternate data streams and trailing dots or spaces are unsupported. The directory ID includes its creation time. A filesystem that changes this value can require selecting the folder again.

Linux has been tested end to end. Native Windows and macOS verification is pending. Web and mobile builds do not register these tools.

The model and the chat activity list use `read`, `search`, `create` and `edit`. Existing approval records and checkpoints keep their original internal IDs. Use `read` for a single file and `search` for a case-sensitive literal of up to 256 bytes. Search returns the first matching line number per file and stops after 512 directory entries, two seconds of traversal or 8 KiB of matches.

By default, dotfiles are excluded. For a specific project file, the model can pass `include_hidden: true` to `read`, `create`, `edit` or `revert_edit`. Supported paths include `.gitignore`, `.editorconfig`, `.env.example`, and files under `.github/` and `.devcontainer/`. The [project dotfile list](../src/workspace/path.cpp) restricts this option. Private files such as `.env` and `.ssh/id_rsa`, Git internals, links and files with native hidden flags stay excluded. Search still skips hidden paths. Existing folder grants, project guidance and approval requirements apply.

For authorized desktop work the model receives the OS and, when available, the shell interpreter in its instructions. Windows uses the system command processor by default and can run PowerShell, Bash or WSL according to the terminal selection. Linux and macOS default to `/bin/sh`. The terminal list combines duplicate paths such as `/bin/bash` and `/usr/bin/bash` when they identify the same shell. Distinct shells with the same name show their full paths. Use `create` and `edit` to write file contents. A change of shell invalidates a pending shell command.

A Chat Completions response can request several tools. Ariamist matches streamed argument fragments by index, processes calls in order and returns a result for each call ID. Approving one command does not approve subsequent commands. If a stream fails after a command ran, inspect its output and the working tree before sending a follow-up. Automatic replay could repeat side effects.

The following operations require separate approval by default. Review the target and proposed change or command. Use **Deny** to decline or the stop button to cancel a running turn.

- Use `edit` to replace one or more unique text fragments in an existing user-owned writable file. Each side of each hunk and the resulting file are limited to 64 KiB each. **Draft rollback** inserts an editable request for the model. Send it and review the inverse change before approving. The original edit must belong to this conversation and the file must still match its recorded version.
- Create a new UTF-8 file of at most 64 KiB with `create`. Supply the complete content and a new relative path using forward slashes. The parent directory must already exist. An existing file requires `read` and `edit`. Long approval previews show the total byte count and truncate only between UTF-8 characters.
- Run a non-interactive command with `shell` in an authorized folder. The command runs under your account with your environment and has no sandbox. Review it before approving. Foreground commands stop on cancellation or timeout (default 30 seconds, maximum 300 seconds).
- Create one private directory directly under the root with `mkdir`, or count newlines in a validated file snapshot with `wc_lines`. Linux runs these fixed executables under `/usr/bin` without a shell, with a three-second timeout and at most 64 bytes of output. Windows and macOS create the directory and count newlines in process. The legacy `run_command` tool remains limited to these fixed operations.

On Linux, request one administrator command at a time. Begin a foreground command with `sudo` or `pkexec` (also recognized under `/usr/bin` and `/bin`). Ariamist asks for approval for these direct commands even in a session with automatic approval. Review the exact command and directory before you approve. The default timeout is 120 seconds including authentication. Enter any password only in the desktop dialog, never in chat, the command or standard input.

- [sudo](https://man7.org/linux/man-pages/man8/sudo.8.html) uses `-A -k` to request a graphical helper without updating the sudo credential cache. Ariamist honors an absolute `SUDO_ASKPASS` path, looks for installed desktop helpers, then leaves helper selection to sudo. Install `openssh-askpass` on Fedora or `ssh-askpass-gnome` on Ubuntu if needed.
- [pkexec](https://polkit.pages.freedesktop.org/polkit/pkexec.1.html) uses the desktop Polkit agent with the working directory preserved and terminal fallback disabled. The two commands use separate system authorization policies. Ariamist never substitutes one for the other or retries a failed command automatically.

Only the leading executable is adapted. Shell scripts, aliases, and later commands in a chain are outside this check. The shell itself still runs as your user. The session approval setting is not a sandbox.

Expand a **Shell** step in chat to see the command, combined standard output and error, and exit status. **Copy** includes the command and retained output. Foreground commands keep the first 128 KiB. Completed foreground receipts with an exit code can be viewed after restarting. Keep secrets out of commands and output.

To keep working while a server runs, ask the agent to “start npm run dev in the background and check the startup log”. On desktop, these calls share the usual tool approval rules.

- Start with `{"command":"npm run dev","background":true}`. Omit `timeout_ms` and keep the server attached to its shell. Avoid `&` or daemon mode. The returned `job_id` confirms shell launch. Check the service separately for readiness.
- Read output with `{"action":"logs","job_id":"…"}` or stop with `{"action":"stop","job_id":"…"}` in the same authorized chat. You can also stop a job directly from its expanded chat step or the **Terminal** tab in the right sidebar.
- Up to four background commands can run across the app. They outlive a chat turn and have no timeout. They stop on access revocation or normal app exit. Restarting the app never restarts a server.
- A background job keeps the latest 128 KiB in memory. While running, the expanded view shows up to the latest 16 KiB. Finished jobs may be evicted as new commands run. The launch receipt and explicit log or stop snapshots are saved locally.

If a file changes during review, use **Draft new request** to have the model read it again. Replacement checks the version and stages a file in the same directory. Linux and macOS use advisory locking and rename. Windows uses `ReplaceFileW` with metadata merging. Avoid concurrent writes during approval, since the last check and rename are separate operations. If a result is unknown after an interruption, inspect the target before requesting any other change.

Local SQLite stores tool history and receipts, including the edited fragments needed for rollback. Deleting a chat clears its host receipts. Deleting history cannot undo changes on disk.

**Revoke access** stops further access for this chat. Changing model versions, disabling the model, archiving the chat or exiting also clears the grant. **Forget folder** disconnects all associated chats. Neither action deletes history or retracts anything already transmitted. After moving a directory on the same filesystem, select it again to reconnect its chats. A replacement at the old location cannot inherit access.

## Reviewing edit versions

In an authorized folder chat, select a file card in the transcript and choose **Review**, or open **Versions** to browse approved edits, newest first. Each chat tracks its own versions per file. The review shows the exact changed fragment, with document views for Markdown, text and reStructuredText, report views for CSV, TSV and log files, and a code diff for other files. The review never reloads the entire file. **Source and approval** shows the original chat, Run, tool call, approval, plan and file versions.

For the latest version, **Propose revision** replaces the approved fragment and **Propose rollback** reverses it. These actions use a local approval plan without calling the model. Review the exact replacement in chat. Approval requires a live grant and an unchanged file. A successful operation publishes a new version and leaves earlier links intact. Reauthorize after restarting to open those links. If the app exits after writing the file but before publishing the version, recovery can verify a recorded effect without creating a new review card.

## Image attachments

Expand a Chat Completions, Gemini GenerateContent or Gemini Interactions model in the provider editor. Enable **Model accepts images** only if the specific endpoint accepts vision requests. This setting is off by default and belongs to the saved model revision. The text-only connection probe cannot verify image support.

Use **Add image**, paste an image or drop PNG and JPEG files into the main composer. Each image must be at most 2 MiB and 16 megapixels. Each message accepts up to four images totaling at most 3 MiB. Other input and history count toward the model context budget. Click a thumbnail before or after sending to view the full image and copy it. Switching to a text-only model keeps the draft until you remove the images or select a compatible model.

Draft images stay in memory. Submitting an image to a normal conversation stores its exact bytes in the local profile, including any embedded metadata. Click the image entry to preview it after restart. A normal follow-up does not automatically send the previous image again. Deleting the conversation removes the stored images. Side chats do not inherit images from the parent conversation. After the first side chat question you can paste or drop images into its separate composer when the session model accepts images. Side chat images live in memory until exit with a combined 16 MiB limit.

## Personal and folder skills

On desktop, open **Settings → Skills**. Choose a location for your skill.

- **Personal skills** are available across regular chats, including chats with no project. Ariamist creates a `skills` directory next to `ariamist.sqlite3` in its application data directory. Click **Open folder**, then add `<name>/SKILL.md` inside it. This gives the model no access to your other files.
- **Folder skills** live in `skills/<name>/SKILL.md` in the current chat folder. Review the folder and model before granting read access. Each chat needs its own permission.

Refresh after adding or editing files. Search by name and expand a row to review instructions and reference filenames locally. Select a model that supports tools to use a skill. In the composer, `personal/<name>` and `skills/<name>` distinguish packages with the same name.

A personal skill switch applies across chats. A folder skill switch applies only to chats using that folder. Disabling a skill leaves its files intact and hides it from the composer. If a draft already uses it, remove the skill or enable it again before sending.

Pick **Use in chat** to attach a skill to the current draft, or choose **+ → Choose skill** in the composer. The same menu includes **Manage skills** even when every skill is disabled. Only the selected instructions go to the model when you send the message. It can request text from the selected package’s `references/*.md` and `references/*.txt` with AgentKit’s skill reader. Ariamist does not run scripts from a skill.

Changing the instructions or a reference invalidates the earlier version. Select the new version before sending again. For folder skills, revoking access keeps the draft in the editor until you remove the skill or restore access. The desktop reader applies the existing folder restrictions and 64 KiB per-file limit, with up to 64 skill directories, 16 references per package and a 4 MiB discovery budget.

## MCP servers and tool access

Open **Settings → MCP servers** to list the tools advertised by a server. The test uses an isolated AgentKit catalog and closes it after discovery. Testing alone never saves the connection or grants access.

- **HTTP** accepts HTTPS endpoints, or HTTP on `127.0.0.1` and `localhost`. Omit embedded credentials, query strings and fragments. Enter the optional bearer token separately. Editing the address clears the token. The client requests JSON or an event stream and does not follow redirects.
- **stdio** is available on Linux. Enter the absolute path of a trusted program and one argument per line. Review the program and arguments before confirming. The server runs under your account with a minimal environment and `/` as its working directory. It is not sandboxed. Do not include secrets in the arguments.

To grant access, select a saved model that supports tools, test the connection, select individual tools and choose **Allow in this chat**. Verify the source, tool names and model revision. Approve or deny each request after reviewing the program or URL and the arguments. Tool descriptions cannot grant permissions. Local folder access is independent.

Enabled servers reconnect on startup, including automatic launch of authorized stdio programs. Addresses, arguments, tool names and model bindings are stored in the profile. Bearer tokens use the system keyring. If a token cannot be stored, the entire grant lasts only until exit. Refresh an existing grant to discover changes to its allowed tools. Disable a grant to withdraw its tools or delete it to remove the configuration and saved token. Changing the allowlist requires a new grant. Updating or disabling the model and archiving the chat disable grants. Switching to another model leaves the original grant unavailable to the new model.

AgentKit closes catalog registration at startup. Each launch reserves eight slots for new grants in addition to existing grants. Restart to add more. Startup discovery runs concurrently with a shared 1.5-second network deadline. Use **Reconnect** for an offline server. A changed or removed tool invalidates its previous approval. Linux tests cover restoration of pending approvals with unchanged descriptors.

The connection uses AgentKit's MCP revision (`2026-07-28` in the tested build) with per-request metadata. Each request has a ten-second deadline and a 1 MiB response limit. **Cancel test** stops the request. **Retry** starts a fresh discovery. The transport marks a disconnected in-flight tool call as unknown and never resends it automatically.
