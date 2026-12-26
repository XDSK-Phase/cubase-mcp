# Tracing a Cubase edit

You changed notes, reconnected, and want to know whether the change took effect. Start with the `request_id` from the original result. Keep it as a decimal **string** throughout the trip. JavaScript numbers can round these IDs.

## While working

- For a normal `applied` or `no_change`, continue working. There is no extra confirmation step.
- If a batch stopped, check the per-item results. An earlier page may have been applied. `not_run` describes only the corresponding item.
- If the result is ambiguous, keep the ID. Ask `project_history` about that ID in the same project, or read the affected property. A missing history row alone cannot tell you whether a write ran. Do not replay the batch to find out.
- A targeted undo uses the returned `undo` advice when available. Use `undo_edit` with the indicated scope and ID if you choose to undo. A different top entry may belong to a person. Generic project and mixer undo follow the current native stack.

Example with an illustrative ID, using the MCP tool `project_history`.

```json
{"request_id":"1700000000000000123"}
```

The edit, receipt retention and a combined history entry can all have different IDs. An automation Read switch can have its own step. Recording may put changes into the take. A save can separate two operations. Check the actual history position before interpreting a step count.

A rendered WAV, the temporary Stop and the subsequent Play have separate outcomes. A lost Play reply does not invalidate a completed file. If `playback_pause` is uncertain and `export_submitted=false`, inspect the transport first. Neither case calls for replaying the entire job.

## Choosing what to undo

| Intent | Use |
| --- | --- |
| Inspect a tool's last known outcome | `project_history(request_id="…")` and the result for the relevant item. The current project and mixer histories are separate. |
| Undo an identified group | If the receipt provides a supported `undo_edit` scope and ID, check which group it names. A combined entry includes every member. |
| Step backward or forward in Cubase | `project_undo`, `project_redo`, `mixer_undo` and `mixer_redo` are scopes of `undo_edit`. They follow the top of the corresponding history, regardless of who changed it. |
| Reverse a particular insert reordering | Pass the returned `restore_order` arguments to `plugin_slot_control` while the rack matches. This is a new reorder operation, independent of stepping through mixer history. |
| Continue a partial audio deletion | Review `deleted_event_ids`, `failed_batch` and `not_sent_event_ids`. A refused group can be included in the unsent list. A group with an unknown outcome must be resolved separately. |

A registered request may come from a different MCP connection. `is_ours` is insufficient to identify an individual user or client. Avoid inferring an author from an unregistered entry.

## Find the relevant call offline

The diagnostic command reads files. It does not connect to Cubase, repeat a write, change a pending receipt or issue undo. Run it in the Python environment containing the same client. The example uses the standard public mailbox and journal. If you passed `--state-dir` or `--mailbox` at launch, use those directories here.

```powershell
$box = Join-Path $env:LOCALAPPDATA 'Cubase MCP\cubase-internals'
$state = Join-Path $env:LOCALAPPDATA 'Cubase MCP\requests'
python -B -m cubase_mcp.diagnose_receipt 1700000000000000123 --mailbox $box --state-dir $state
```

If all you saved is a single JSON result, give it to `--result`. It accepts the object itself, a `structuredContent` wrapper, or an `out` wrapper. You can also supply an ID. No additional data collection is required to inspect a saved result.

```powershell
python -B -m cubase_mcp.diagnose_receipt --result .\one-edit.json --state-dir $state --mailbox $box
```

| Output | What to look for |
| --- | --- |
| `request_ids`, `calls` | Related IDs and available tool or native call records, including batch children |
| `journal`, `history` | Local publication state and history associations, where recorded |
| `publication`, `archives` | Evidence the bridge received or answered a request, when a mailbox is supplied |
| `clues`, `locations` | Possible inconsistencies and their paths inside a saved result, such as differing final and folded undo counts |
| `history_context` | Extra information about recording, separate Read changes or saves |
| `gaps`, `missing_archive_ids`, `skipped_rows` | Sources that were disabled, truncated, expired, unavailable or unreadable |

A clue describes a discrepancy worth investigating. The command does not decide whether to keep the musical edit. A late reply, a rotated file and an unseen request are different possibilities.

## Compare saved results offline

Run this on files you already own. It does not enable tracing or consult a journal.

```powershell
python -B -m cubase_mcp.diagnose_receipt --survey .\example.json .\captures
python -B -m cubase_mcp.diagnose_receipt --survey .\batches.jsonl --tool cubase_batch
```

A named file can contain a raw result, an array of results, an `out` wrapper or `structuredContent`. A directory is scanned one level deep for JSON and JSONL. To avoid unrelated settings the directory scan recognizes `structuredContent`, a `tool` name with `out`, or a completed script client record. Filtering by `--tool` requires a matching top-level name. One JSON file or JSONL line can be up to 16 MiB. Invalid or unrelated entries count as skipped.

The script client's `--log` JSONL format is supported directly. A start without a matching end for the same tool and stamp in the same file contributes to `client_starts_without_end`. This is a gap in the log. The operation may still be running, or the file may have been truncated. The time stamp is local to the caller and cannot be used as a bridge request ID. The scanner never repeats the request.

In an example, `input` is the 1-based argument number. `file` is zero for an explicit filename or the 1-based ordinal in a directory sorted by lowercase name, then original name. `line` starts at one. Array positions in `path` start at zero. An unrecognized field is shown as `field[N]` with the 1-based position in the object. The report shows counts and up to 30 examples without copying project paths, raw arguments or error text.

A disagreement between folded history and the stated step count, a suggested replay of a pending write, a lost request link and an incomplete correlation all merit different follow-ups. The scan can flag an issue but cannot prove every receipt correct. Use `--result` on a specific capture for context.

## Optional local tracing

If the caller loses the ID, enable a private trace folder in the **server process environment before launch**. Use an absolute path. Restart just the MCP server with that environment. This option is off by default.

```powershell
$env:CUBASE_MCP_TRACE_DIR = Join-Path $env:LOCALAPPDATA 'Cubase MCP\diagnostics'
# Start your usual MCP server from this environment, then reproduce the issue.
python -B -m cubase_mcp.diagnose_receipt --recent 5
python -B -m cubase_mcp.diagnose_receipt --recent 3 --tool audio_event_edit
```

In another shell use `--trace-dir PATH`. To stop recording, remove the environment variable from the server's launch configuration and reconnect. No new Cubase command is sent for tracing. Each process rotates its own JSONL file at about 8 MiB, keeping one previous file. The event list is capped at 4,096 per call. Old process files remain in that folder until you remove them.

Trace records use selected IDs, operation names, timing and outcome fields. The separate local recovery journal may contain native history labels, including track names. Project files, raw results, mailbox archives, journals and traces are private. For an issue, share the client version, bridge build, tool, approximate timing and sanitized field names or flags. Omit personal paths, content and raw logs.

## For maintainers

Turn a real contradiction into a small synthetic fixture. Keep the send count in the assertion, particularly for lost responses. Try a known refusal, successful submission with a missing reply, successful edit with lost retention, a reconnect and a later unrelated edit. Pick the scenarios that exercise the changed code. New supported fields or tools can be checked with the [inventory comparison](CONTRACTS.md). These diagnostics run outside the editing workflow.
