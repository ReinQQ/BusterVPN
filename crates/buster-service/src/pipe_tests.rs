//! Real Windows transport and service dispatch, without starting SCM or the production listener.
use super::*;
use buster_windows::ipc::BusterServiceClient;
use std::sync::atomic::{AtomicUsize, Ordering};
use tokio::{net::windows::named_pipe::ClientOptions, time::timeout};

const DEADLINE: Duration = Duration::from_secs(5);

fn pipe() -> Result<(String, NamedPipeServer)> {
    static NEXT: AtomicUsize = AtomicUsize::new(0);
    let name = format!(
        r"\\.\pipe\BusterVPNTest_{}_{}",
        std::process::id(),
        NEXT.fetch_add(1, Ordering::Relaxed)
    );
    let listener = create_ipc_pipe_server(&name, true)?;
    Ok((name, listener))
}

async fn serve(name: &str, mut listener: NamedPipeServer, count: usize) -> Result<()> {
    let ctx = ServiceContext::new(PathBuf::new());
    for i in 0..count {
        listener.connect().await?;
        let next = if i + 1 < count {
            Some(create_ipc_pipe_server(name, false)?)
        } else {
            None
        };
        handle_client_connection(listener, ctx.clone()).await;
        let Some(next) = next else { break };
        listener = next;
    }
    Ok(())
}

#[tokio::test]
async fn ping_and_get_status() -> Result<()> {
    let (name, listener) = pipe()?;
    let client = async {
        assert_eq!(
            BusterServiceClient::send_request_to(&name, "Ping", None).await?,
            "Pong"
        );
        let value = BusterServiceClient::send_request_to(&name, "GetStatus", None).await?;
        let status: ServiceStatusReport = serde_json::from_value(value)?;
        assert_eq!(status.status, ConnectionStatus::Disconnected);
        Ok::<_, anyhow::Error>(())
    };
    timeout(DEADLINE, async {
        tokio::try_join!(serve(&name, listener, 2), client)
    })
    .await??;
    Ok(())
}

#[tokio::test]
async fn server_rejects_oversized_request_without_newline() -> Result<()> {
    let (name, listener) = pipe()?;
    let client = async {
        let mut client = ClientOptions::new().open(&name)?;
        client
            .write_all(&vec![b'x'; MAX_IPC_RECORD_BYTES + 1])
            .await?;
        let line = read_bounded_line(&mut BufReader::new(client), MAX_IPC_RECORD_BYTES)
            .await?
            .context("no error response")?;
        let response: IpcResponse = serde_json::from_str(&line)?;
        assert!(response
            .error
            .context("expected rejection")?
            .contains("exceeds maximum size"));
        Ok::<_, anyhow::Error>(())
    };
    timeout(DEADLINE, async {
        tokio::try_join!(serve(&name, listener, 1), client)
    })
    .await??;
    Ok(())
}

async fn read_ping(listener: &mut NamedPipeServer) -> Result<()> {
    listener.connect().await?;
    let line = read_bounded_line(&mut BufReader::new(listener), MAX_IPC_RECORD_BYTES)
        .await?
        .context("no request")?;
    assert_eq!(serde_json::from_str::<IpcRequest>(&line)?.method, "Ping");
    Ok(())
}

#[tokio::test]
async fn client_rejects_oversized_response_without_newline() -> Result<()> {
    let (name, mut listener) = pipe()?;
    let server = async {
        read_ping(&mut listener).await?;
        listener
            .write_all(&vec![b'x'; MAX_IPC_RECORD_BYTES + 1])
            .await?;
        listener.flush().await?;
        Ok::<_, anyhow::Error>(())
    };
    let client = async {
        let error = BusterServiceClient::send_request_to(&name, "Ping", None)
            .await
            .unwrap_err();
        assert!(
            matches!(
                error.downcast_ref::<BoundedReadError>(),
                Some(BoundedReadError::Oversized { .. })
            ),
            "{error:#}"
        );
        Ok::<_, anyhow::Error>(())
    };
    timeout(DEADLINE, async { tokio::try_join!(server, client) }).await??;
    Ok(())
}

#[tokio::test]
async fn early_drop_releases_handler_for_next_client() -> Result<()> {
    let (name, listener) = pipe()?;
    let client = async {
        let mut partial = ClientOptions::new().open(&name)?;
        partial.write_all(br#"{"id":1,"method":"Pi"#).await?;
        partial.flush().await?;
        drop(partial);
        assert_eq!(
            BusterServiceClient::send_request_to(&name, "Ping", None).await?,
            "Pong"
        );
        Ok::<_, anyhow::Error>(())
    };
    timeout(DEADLINE, async {
        tokio::try_join!(serve(&name, listener, 2), client)
    })
    .await??;
    Ok(())
}

#[tokio::test]
async fn disconnect_after_request_returns_bounded_error() -> Result<()> {
    let (name, mut listener) = pipe()?;
    let server = async move {
        read_ping(&mut listener).await?;
        listener.disconnect()?;
        Ok::<_, anyhow::Error>(())
    };
    let client = async {
        let error = BusterServiceClient::send_request_to(&name, "Ping", None)
            .await
            .unwrap_err();
        assert!(error.to_string().contains("response"), "{error:#}");
        Ok::<_, anyhow::Error>(())
    };
    timeout(DEADLINE, async { tokio::try_join!(server, client) }).await??;
    Ok(())
}
