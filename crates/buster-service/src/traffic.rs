use super::ServiceState;
use std::{
    sync::Arc,
    time::{Duration, Instant},
};
use tokio::sync::{watch, Mutex};

#[derive(Default)]
pub(super) struct SessionTraffic {
    connected: Option<Instant>,
    previous: Option<(Instant, u64, u64)>,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
    pub rx_rate: u64,
    pub tx_rate: u64,
}

fn rate(bytes: u64, elapsed: Duration) -> u64 {
    let value = u128::from(bytes) * 1_000_000_000 / elapsed.as_nanos().max(100_000_000);
    u64::try_from(value).unwrap_or(u64::MAX)
}

impl SessionTraffic {
    pub fn connect(&mut self, now: Instant) {
        *self = Self {
            connected: Some(now),
            ..Self::default()
        };
    }

    pub fn duration(&self, now: Instant) -> u64 {
        self.connected
            .map_or(0, |start| now.saturating_duration_since(start).as_secs())
    }

    pub fn available(&self) -> bool {
        self.previous.is_some()
    }

    fn sample(&mut self, now: Instant, octets: Option<(u64, u64)>) {
        let Some((rx, tx)) = octets else {
            self.previous = None;
            self.rx_rate = 0;
            self.tx_rate = 0;
            return;
        };
        if let Some((last, prev_rx, prev_tx)) = self.previous {
            let elapsed = now.saturating_duration_since(last);
            if elapsed < Duration::from_millis(100) {
                return;
            }
            // Accumulate deltas so an adapter reset neither erases prior traffic
            // nor turns a decreasing OS counter into an unsigned spike.
            let received = rx.saturating_sub(prev_rx);
            let sent = tx.saturating_sub(prev_tx);
            self.rx_bytes = self.rx_bytes.saturating_add(received);
            self.tx_bytes = self.tx_bytes.saturating_add(sent);
            self.rx_rate = rate(received, elapsed);
            self.tx_rate = rate(sent, elapsed);
        }
        self.previous = Some((now, rx, tx));
    }
}

pub(super) async fn sample_session(
    state: Arc<Mutex<ServiceState>>,
    id: u64,
    mut cancel: watch::Receiver<()>,
) {
    let mut interval = tokio::time::interval(Duration::from_secs(1));
    interval.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    loop {
        tokio::select! {
            _=cancel.changed()=>return,
            _=interval.tick()=>{}
        }
        let sample = tokio::task::spawn_blocking(buster_windows::tun_octets)
            .await
            .ok()
            .flatten();
        let now = Instant::now();
        let mut st = state.lock().await;
        if !st.is_current(id) || !st.tun_enabled {
            return;
        }
        st.traffic.sample(now, sample);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn baseline_rates_and_duration() {
        let mut t = SessionTraffic::default();
        let start = Instant::now();
        t.connect(start);
        assert!(!t.available());
        t.sample(start, Some((900, 700)));
        assert_eq!((t.rx_bytes, t.tx_bytes), (0, 0));
        t.sample(start + Duration::from_secs(2), Some((1100, 800)));
        assert!(t.available());
        assert_eq!(
            (t.rx_bytes, t.tx_bytes, t.rx_rate, t.tx_rate),
            (200, 100, 100, 50)
        );
        assert_eq!(t.duration(start + Duration::from_secs(2)), 2);
    }

    #[test]
    fn rapid_samples_resets_and_absence_do_not_spike() {
        let mut t = SessionTraffic::default();
        let start = Instant::now();
        t.connect(start);
        t.sample(start, Some((200, 300)));
        for ms in [0, 1, 99] {
            t.sample(start + Duration::from_millis(ms), Some((210, 305)));
            assert_eq!((t.rx_rate, t.tx_rate), (0, 0));
        }
        t.sample(start + Duration::from_millis(100), Some((210, 305)));
        assert_eq!((t.rx_rate, t.tx_rate), (100, 50));
        t.sample(start + Duration::from_secs(1), Some((1, 2)));
        assert_eq!(
            (t.rx_bytes, t.tx_bytes, t.rx_rate, t.tx_rate),
            (10, 5, 0, 0)
        );
        t.sample(start + Duration::from_secs(2), Some((21, 3)));
        assert_eq!((t.rx_bytes, t.tx_bytes), (30, 6));
        t.sample(start + Duration::from_secs(3), None);
        assert!(!t.available());
        t.sample(start + Duration::from_secs(4), Some((u64::MAX, u64::MAX)));
        assert_eq!(
            (t.rx_bytes, t.tx_bytes, t.rx_rate, t.tx_rate),
            (30, 6, 0, 0)
        );
        assert_eq!(rate(u64::MAX, Duration::from_millis(100)), u64::MAX);
    }

    #[test]
    fn disconnect_and_new_session_clear_traffic() {
        let mut state = ServiceState::default();
        let (first, _) = state.begin_session().unwrap();
        let start = Instant::now();
        state.traffic.connect(start);
        state.traffic.sample(start, Some((0, 0)));
        state
            .traffic
            .sample(start + Duration::from_secs(1), Some((20, 30)));
        state.cancel_session();
        assert!(!state.traffic.available());
        assert_eq!(state.traffic.duration(start + Duration::from_secs(2)), 0);
        let (next, _) = state.begin_session().unwrap();
        assert_ne!(first, next);
        assert!(!state.is_current(first));
        assert_eq!((state.traffic.rx_bytes, state.traffic.tx_bytes), (0, 0));
    }
}
