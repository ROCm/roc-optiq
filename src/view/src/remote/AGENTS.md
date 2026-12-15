# Remote browsing and SSH

Configure with `-DROCPROFVIS_ENABLE_REMOTE=ON` for SSH. [Remote profiling](../profiler/AGENTS.md) also needs `-DROCPROFVIS_ENABLE_PROFILER=ON`.

- Run one operation per [SshSession](rocprofvis_ssh_session.h) at a time. After failure, poll `IsIdle()` before starting the next phase: the previous job may still hold the connection.
- `IsConnected()` does not mean authenticated; check `IsAuthenticated()`.
- Auth prompts and host-key checks are drawn by `RenderSshAuthModals`. A session drawn inside its owner's modal calls `SetAuthModalSelfManaged(true)`, or the second top-level modal dismisses the owner's.
- Treat a zero operation ID from `Start*` as failure. Filter `AppMonitor` events by operation ID; several phases emit the same event type.
- Keep passwords and passphrases in [SecretStore](rocprofvis_secret_store.h). It also builds for Ask Optiq with SSH disabled, so keep it independent of SSH libraries.

For session changes, cover cancellation during a transfer and retry after a failed phase. Check that late events don't advance a different operation.
