use super::*;
use std::collections::VecDeque;
use std::process::ExitStatus;
use tokio::task::JoinHandle;

pub(super) struct SessionCore {
    pub name: &'static str,
    pub process: CoreProcessManager,
    output: JoinHandle<VecDeque<LogLine>>,
}

impl SessionCore {
    pub fn capture(
        mut process: CoreProcessManager,
        state: &Arc<Mutex<ServiceState>>,
        session_id: u64,
        name: &'static str,
    ) -> Self {
        let (tx, mut rx) = tokio::sync::mpsc::channel::<LogLine>(200);
        process.start_log_streaming(tx);
        let state = Arc::downgrade(state);
        // Only the two pipe readers own senders. Channel EOF also covers queued records.
        let output = tokio::spawn(async move {
            let mut tail = VecDeque::new();
            while let Some(mut line) = rx.recv().await {
                let Some(state) = state.upgrade() else { break };
                line.text = redact_log(&line.text);
                if line.level == LogLevel::Error {
                    let text = line.text.to_ascii_lowercase();
                    if text.contains("panic") || text.contains("fatal") {
                        error!(name, session_id, "Core failure: {}", line.text);
                    }
                }
                let mut st = state.lock().await;
                if !st.is_current(session_id) {
                    break;
                }
                if tail.len() == 100 {
                    tail.pop_front();
                }
                tail.push_back(line.clone());
                st.push_log(line);
            }
            tail
        });
        Self {
            name,
            process,
            output,
        }
    }

    fn take_exited(slot: &mut Option<Self>) -> Option<(Self, ExitStatus)> {
        let core = slot.as_mut()?;
        match core.process.try_wait() {
            Ok(Some(status)) => Some((slot.take()?, status)),
            Ok(None) => None,
            Err(e) => {
                warn!(
                    name = core.name,
                    pid = core.process.pid(),
                    "Process query failed, retrying: {e}"
                );
                None
            }
        }
    }

    async fn report(mut self, status: ExitStatus) -> LogLine {
        let name = self.name;
        let pid = self.process.pid();
        let code = status.code().map_or_else(
            || "unknown".to_owned(),
            |code| format!("{code} (0x{code:08X})"),
        );
        let reason = format!("[watchdog] {name} (pid={pid}) exited unexpectedly with code {code}");
        match tokio::time::timeout(Duration::from_millis(500), &mut self.output).await {
            Ok(Ok(tail)) => {
                for line in tail {
                    error!(name, pid, stream = ?line.stream, "Core tail: {}", line.text);
                }
            }
            result => {
                self.output.abort();
                warn!(
                    name,
                    pid,
                    timeout = result.is_err(),
                    "Incomplete pipe drain"
                );
                error!(
                    name,
                    pid,
                    "Stderr tail: {}",
                    redact_log(&self.process.recent_stderr())
                );
            }
        }
        error!(target: "buster_service", "{reason}");
        LogLine::new(reason, LogStream::Stderr, LogLevel::Error)
    }
}

impl ServiceContext {
    // The transition gate excludes disconnect/reconnect, but readers need the state lock.
    pub(super) async fn check_cores(&self, session_id: u64) -> bool {
        let exited = {
            let mut state = self.state.lock().await;
            if !state.is_current(session_id) || state.status != ConnectionStatus::Connected {
                return true;
            }
            [
                SessionCore::take_exited(&mut state.core_process),
                SessionCore::take_exited(&mut state.sidecar_process),
            ]
        };
        if exited.iter().all(Option::is_none) {
            return false;
        }
        let drain = |exit: Option<(SessionCore, ExitStatus)>| async move {
            let (child, status) = exit?;
            Some(child.report(status).await)
        };
        let [core, sidecar] = exited;
        let (core, sidecar) = tokio::join!(drain(core), drain(sidecar));
        {
            let mut state = self.state.lock().await;
            for summary in [core, sidecar].into_iter().flatten() {
                state.tunnel_error = Some(summary.text.clone());
                state.last_crash = Some(summary.clone());
                state.push_log(summary);
            }
            if state.core_process.is_none() && state.sidecar_process.is_none() {
                let note = "[watchdog] no remaining sibling to stop";
                info!("{note}");
                state.push_log(LogLine::new(note, LogStream::Stderr, LogLevel::Info));
            }
        }
        if let Err(e) = self.cleanup_tunnel_resources(ConnectionStatus::Error).await {
            error!("Watchdog cleanup failed: {e:#}");
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn nonzero_child_drains_stderr_before_summary_and_retains_reason() -> Result<()> {
        let exe = PathBuf::from(std::env::var("SystemRoot")?)
            .join("System32/WindowsPowerShell/v1.0/powershell.exe");
        let state = Arc::new(Mutex::new(ServiceState::default()));
        let (id, _cancel) = state.lock().await.begin_session()?;
        let process = CoreProcessManager::spawn_core(
            &exe,
            vec![
                "-NoProfile".into(), "-NonInteractive".into(), "-Command".into(),
                "[Console]::WriteLine('stdout-tail'); [Console]::Error.Write('panic-tail'); exit 23".into(),
            ],
            Arc::new(SafeJobObject::new()?),
        )?;
        let pid = process.pid();
        let mut slot = Some(SessionCore::capture(process, &state, id, "xray.exe"));
        let (core, status) = tokio::time::timeout(Duration::from_secs(5), async {
            loop {
                if let Some(exit) = SessionCore::take_exited(&mut slot) {
                    break exit;
                }
                tokio::time::sleep(Duration::from_millis(10)).await;
            }
        })
        .await?;
        let line = core.report(status).await;
        assert_eq!(
            line.text,
            format!(
                "[watchdog] xray.exe (pid={pid}) exited unexpectedly with code 23 (0x00000017)"
            )
        );
        let mut st = state.lock().await;
        assert!(st
            .recent_logs
            .iter()
            .any(|l| l.stream == LogStream::Stderr && l.text.contains("panic-tail")));
        assert!(st
            .recent_logs
            .iter()
            .any(|l| l.stream == LogStream::Stdout && l.text.contains("stdout-tail")));
        st.last_crash = Some(line.clone());
        st.push_log(line.clone());
        for _ in 0..401 {
            st.push_log(LogLine::classify("traffic", LogStream::Stdout));
        }
        let logs = st.logs();
        assert_eq!(logs.len(), 400);
        assert_eq!(logs[0], line);
        Ok(())
    }
}
