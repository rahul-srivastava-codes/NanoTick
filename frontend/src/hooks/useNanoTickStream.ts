import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type {
  AuditEntry,
  ConnectionMode,
  ControlUpdate,
  HistoryPoint,
  L2Level,
  StrategyParams,
  SystemLogEntry,
  TelemetryFrame,
} from '../types/telemetry';

const WS_URL = import.meta.env.VITE_WS_URL || 'ws://127.0.0.1:8080/ws';
const API_URL = import.meta.env.VITE_API_URL || 'http://127.0.0.1:8080/api/control';
const MAX_HISTORY = 90;

const DEFAULT_PARAMS: StrategyParams = {
  gamma: 0.08,
  kappa: 1.5,
  base_spread_ticks: 4,
  max_inventory: 200,
  max_order_size: 50,
  quote_size: 15,
  max_orders_per_sec: 50000,
  volatility_shock: false,
  feed_running: true,
};

interface MockEngineState {
  midTicks: number;
  inventory: number;
  realizedPnl: number;
  avgEntry: number;
  messagesProcessed: number;
  seqGaps: number;
  ordersAccepted: number;
  ordersRejected: number;
  nextOrderId: number;
  audits: AuditEntry[];
  params: StrategyParams;
}

function createInitialFrame(params: StrategyParams): TelemetryFrame {
  return {
    timestamp_ns: Date.now() * 1_000_000,
    messages_processed: 0,
    seq_gaps: 0,
    best_bid: 99.98,
    best_ask: 100.02,
    mid_price: 100.0,
    reservation_price: 100.0,
    spread_ticks: 4,
    mm_bid: 99.98,
    mm_ask: 100.02,
    mm_bid_size: 15,
    mm_ask_size: 15,
    inventory: 0,
    realized_pnl: 0,
    unrealized_pnl: 0,
    total_pnl: 0,
    volatility: 1.0954,
    imbalance: 0,
    active_orders: 240,
    slab_used_orders: 240,
    slab_cap_orders: 65536,
    latency: {
      p50_ns: 240,
      p99_ns: 680,
      p999_ns: 1420,
      min_ns: 140,
      max_ns: 2800,
      msg_per_sec: 25000,
    },
    risk: {
      orders_accepted: 0,
      orders_rejected: 0,
    },
    queues: {
      feed_to_book_pct: 1.8,
      book_to_risk_pct: 0.9,
      risk_to_book_pct: 0.4,
    },
    params,
    bids: [],
    asks: [],
    audits: [],
  };
}

function stepMockFrame(state: MockEngineState): TelemetryFrame {
  const p = state.params;

  if (p.feed_running) {
    const stepVol = p.volatility_shock ? 2.4 : 0.7;
    const z = (Math.random() + Math.random() + Math.random() - 1.5) * 1.15;
    state.midTicks = Math.max(2000, Math.round(state.midTicks + z * stepVol));
    state.messagesProcessed += Math.floor(650 + Math.random() * 250);
  }

  const midPrice = state.midTicks * 0.01;
  const vol = p.volatility_shock ? 3.85 + Math.random() * 0.7 : 1.08 + Math.random() * 0.2;
  const imbalance = Number(((Math.random() - 0.5) * 0.65).toFixed(4));

  // Avellaneda-Stoikov mock calculation
  const sigma2 = vol * vol;
  const reservationTicks = Math.round(
    state.midTicks - state.inventory * p.gamma * sigma2 * 0.35 + 1.25 * imbalance
  );
  const spreadTicks = Math.max(
    p.volatility_shock ? p.base_spread_ticks * 2 : p.base_spread_ticks,
    Math.round(p.gamma * sigma2 + (2 / Math.max(p.gamma, 0.01)) * Math.log(1 + p.gamma / Math.max(p.kappa, 0.1)))
  );
  const half = Math.max(1, Math.floor(spreadTicks / 2));
  const mmBidTicks = Math.max(1, reservationTicks - half);
  const mmAskTicks = Math.max(mmBidTicks + 2, reservationTicks + half);

  // Simulate occasional MM fill or pre-trade risk rejection
  if (p.feed_running && Math.random() < 0.32) {
    const fillSide: 'BUY' | 'SELL' = Math.random() < 0.5 ? 'BUY' : 'SELL';
    const qty = Math.max(1, Math.min(p.quote_size, Math.floor(4 + Math.random() * p.quote_size)));
    const projectedInv = state.inventory + (fillSide === 'BUY' ? qty : -qty);

    if (p.quote_size > p.max_order_size) {
      state.ordersRejected += 1;
      state.audits.unshift({
        ts: Date.now() * 1_000_000,
        id: state.nextOrderId++,
        kind: 'REJECT',
        side: fillSide,
        price: Number(((fillSide === 'BUY' ? mmBidTicks : mmAskTicks) * 0.01).toFixed(2)),
        qty: p.quote_size,
        reason: 'MAX_ORDER_SIZE_EXCEEDED',
      });
    } else if (Math.abs(projectedInv) > p.max_inventory) {
      state.ordersRejected += 1;
      state.audits.unshift({
        ts: Date.now() * 1_000_000,
        id: state.nextOrderId++,
        kind: 'REJECT',
        side: fillSide,
        price: Number(((fillSide === 'BUY' ? mmBidTicks : mmAskTicks) * 0.01).toFixed(2)),
        qty,
        reason: 'MAX_POSITION_EXCEEDED',
      });
    } else {
      const fillPx = Number(((fillSide === 'BUY' ? mmBidTicks : mmAskTicks) * 0.01).toFixed(2));
      const signed = fillSide === 'BUY' ? qty : -qty;
      if (state.inventory === 0 || (state.inventory > 0 && signed > 0) || (state.inventory < 0 && signed < 0)) {
        const oldNotional = Math.abs(state.inventory) * state.avgEntry;
        const newInv = state.inventory + signed;
        state.avgEntry = (oldNotional + qty * fillPx) / Math.abs(newInv);
        state.inventory = newInv;
      } else {
        const closeQty = Math.min(Math.abs(state.inventory), qty);
        state.realizedPnl +=
          state.inventory > 0
            ? closeQty * (fillPx - state.avgEntry)
            : closeQty * (state.avgEntry - fillPx);
        const newInv = state.inventory + signed;
        if ((state.inventory > 0 && newInv < 0) || (state.inventory < 0 && newInv > 0)) {
          state.avgEntry = fillPx;
        } else if (newInv === 0) {
          state.avgEntry = 0;
        }
        state.inventory = newInv;
      }
      state.ordersAccepted += 1;
      state.audits.unshift({
        ts: Date.now() * 1_000_000,
        id: state.nextOrderId++,
        kind: 'FILL',
        side: fillSide,
        price: fillPx,
        qty,
        reason: 'NONE',
      });
    }
    if (state.audits.length > 24) {
      state.audits.length = 24;
    }
  } else if (p.feed_running) {
    state.ordersAccepted += Math.floor(20 + Math.random() * 15);
  }

  // Generate realistic L2 ladder around mid + MM markers
  const bids: L2Level[] = [];
  const asks: L2Level[] = [];
  const bestBidTicks = state.midTicks - Math.max(1, Math.floor(spreadTicks / 3));
  const bestAskTicks = state.midTicks + Math.max(1, Math.floor(spreadTicks / 3));

  for (let i = 0; i < 12; i++) {
    const bp = bestBidTicks - i;
    const ap = bestAskTicks + i;
    const isMmBid = bp === mmBidTicks || (i === 1 && mmBidTicks < bestBidTicks - 11);
    const isMmAsk = ap === mmAskTicks || (i === 1 && mmAskTicks > bestAskTicks + 11);

    bids.push({
      price: Number((bp * 0.01).toFixed(2)),
      volume: Math.floor(40 + i * 18 + Math.random() * 60 + (isMmBid ? 15 : 0)),
      orders: Math.floor(2 + Math.random() * 6),
      is_mm: isMmBid,
    });
    asks.push({
      price: Number((ap * 0.01).toFixed(2)),
      volume: Math.floor(40 + i * 18 + Math.random() * 60 + (isMmAsk ? 15 : 0)),
      orders: Math.floor(2 + Math.random() * 6),
      is_mm: isMmAsk,
    });
  }

  const unrealized =
    state.inventory > 0
      ? state.inventory * (midPrice - state.avgEntry)
      : state.inventory < 0
        ? -state.inventory * (state.avgEntry - midPrice)
        : 0;

  const p50 = p.feed_running ? Math.round(210 + Math.random() * 65) : 0;
  const p99 = p.feed_running ? Math.round(580 + Math.random() * 240 + (p.volatility_shock ? 140 : 0)) : 0;
  const p999 = p.feed_running ? Math.round(1250 + Math.random() * 550 + (p.volatility_shock ? 320 : 0)) : 0;

  return {
    timestamp_ns: Date.now() * 1_000_000,
    messages_processed: state.messagesProcessed,
    seq_gaps: state.seqGaps,
    best_bid: Number((bestBidTicks * 0.01).toFixed(2)),
    best_ask: Number((bestAskTicks * 0.01).toFixed(2)),
    mid_price: Number(midPrice.toFixed(2)),
    reservation_price: Number((reservationTicks * 0.01).toFixed(2)),
    spread_ticks: bestAskTicks - bestBidTicks,
    mm_bid: Number((mmBidTicks * 0.01).toFixed(2)),
    mm_ask: Number((mmAskTicks * 0.01).toFixed(2)),
    mm_bid_size: p.quote_size,
    mm_ask_size: p.quote_size,
    inventory: state.inventory,
    realized_pnl: Number(state.realizedPnl.toFixed(2)),
    unrealized_pnl: Number(unrealized.toFixed(2)),
    total_pnl: Number((state.realizedPnl + unrealized).toFixed(2)),
    volatility: Number(vol.toFixed(4)),
    imbalance,
    active_orders: Math.floor(310 + Math.random() * 45),
    slab_used_orders: Math.floor(310 + Math.random() * 45),
    slab_cap_orders: 65536,
    latency: {
      p50_ns: p50,
      p99_ns: p99,
      p999_ns: p999,
      min_ns: 120,
      max_ns: p999 + 420,
      msg_per_sec: p.feed_running ? Math.floor(24200 + Math.random() * 1600) : 0,
    },
    risk: {
      orders_accepted: state.ordersAccepted,
      orders_rejected: state.ordersRejected,
    },
    queues: {
      feed_to_book_pct: p.feed_running ? Number((1.2 + Math.random() * 2.8).toFixed(2)) : 0,
      book_to_risk_pct: p.feed_running ? Number((0.6 + Math.random() * 1.9).toFixed(2)) : 0,
      risk_to_book_pct: p.feed_running ? Number((0.3 + Math.random() * 1.1).toFixed(2)) : 0,
    },
    params: { ...p },
    bids,
    asks,
    audits: [...state.audits],
  };
}

export function useNanoTickStream() {
  const [mode, setMode] = useState<ConnectionMode>('CONNECTING');
  const [frame, setFrame] = useState<TelemetryFrame>(() => createInitialFrame(DEFAULT_PARAMS));
  const [history, setHistory] = useState<HistoryPoint[]>([]);
  const [localParams, setLocalParams] = useState<StrategyParams>(DEFAULT_PARAMS);
  const [frontendLogs, setFrontendLogs] = useState<SystemLogEntry[]>([]);
  const [sessionAudits, setSessionAudits] = useState<AuditEntry[]>([]);
  const seenAuditsRef = useRef<Set<string>>(new Set());

  const wsRef = useRef<WebSocket | null>(null);
  const modeRef = useRef<ConnectionMode>('CONNECTING');
  const tickIdxRef = useRef<number>(0);

  const pushFrontendLog = useCallback(
    (
      level: SystemLogEntry['level'],
      section: string,
      file: string,
      line: number,
      msg: string
    ) => {
      const entry: SystemLogEntry = {
        ts: Date.now() * 1_000_000,
        level,
        section,
        file,
        line,
        msg,
        source: 'FRONTEND',
      };
      setFrontendLogs((prev) => [entry, ...prev].slice(0, 32));
    },
    []
  );

  const mockStateRef = useRef<MockEngineState>({
    midTicks: 10000,
    inventory: 0,
    realizedPnl: 0,
    avgEntry: 100.0,
    messagesProcessed: 0,
    seqGaps: 0,
    ordersAccepted: 0,
    ordersRejected: 0,
    nextOrderId: 9000001,
    audits: [],
    params: { ...DEFAULT_PARAMS },
  });

  const mergeAudits = useCallback((incoming: AuditEntry[]) => {
    if (!incoming || incoming.length === 0) return;
    const fresh: AuditEntry[] = [];
    for (const entry of incoming) {
      const key = `${entry.ts}-${entry.id}-${entry.kind}`;
      if (!seenAuditsRef.current.has(key)) {
        seenAuditsRef.current.add(key);
        fresh.push(entry);
      }
    }
    if (fresh.length === 0) return;
    if (seenAuditsRef.current.size > 600) {
      seenAuditsRef.current.clear();
    }
    setSessionAudits((prev) => [...fresh, ...prev].sort((a, b) => b.ts - a.ts).slice(0, 150));
  }, []);

  const appendHistory = useCallback((f: TelemetryFrame) => {
    const idx = ++tickIdxRef.current;
    const now = new Date();
    const label = now.toLocaleTimeString('en-US', {
      hour12: false,
      minute: '2-digit',
      second: '2-digit',
    });
    const pt: HistoryPoint = {
      idx,
      label,
      p50: f.latency.p50_ns,
      p99: f.latency.p99_ns,
      p999: f.latency.p999_ns,
      pnl: f.total_pnl,
      inventory: f.inventory,
      midPrice: f.mid_price,
    };
    setHistory((prev) => {
      const next = [...prev, pt];
      return next.length > MAX_HISTORY ? next.slice(next.length - MAX_HISTORY) : next;
    });
  }, []);

  useEffect(() => {
    let unmounted = false;
    let reconnectTimer: number | undefined;
    let mockFallbackTimer: number | undefined;

    const connect = () => {
      if (unmounted) return;
      try {
        const ws = new WebSocket(WS_URL);
        wsRef.current = ws;

        ws.onopen = () => {
          if (unmounted) return;
          modeRef.current = 'LIVE';
          setMode('LIVE');
          pushFrontendLog('INFO', 'WS_CLIENT', 'useNanoTickStream.ts', 321, `Connected to ${WS_URL}`);
        };

        ws.onmessage = (event) => {
          if (unmounted) return;
          try {
            const parsed = JSON.parse(event.data as string) as TelemetryFrame;
            setFrame(parsed);
            setLocalParams(parsed.params);
            appendHistory(parsed);
            mergeAudits(parsed.audits);
          } catch (err) {
            pushFrontendLog(
              'ERROR',
              'JSON_DECODE',
              'useNanoTickStream.ts',
              335,
              `Telemetry parse error: ${err instanceof Error ? err.message : 'invalid payload'}`
            );
          }
        };

        ws.onerror = () => {
          pushFrontendLog(
            'WARN',
            'WS_CLIENT',
            'useNanoTickStream.ts',
            347,
            `WebSocket connection error on ${WS_URL}; falling back to local mock`
          );
          ws.close();
        };

        ws.onclose = () => {
          if (unmounted) return;
          wsRef.current = null;
          if (modeRef.current === 'LIVE') {
            pushFrontendLog(
              'WARN',
              'WS_CLIENT',
              'useNanoTickStream.ts',
              358,
              `WebSocket disconnected from ${WS_URL}; retrying in 2.5s`
            );
          }
          modeRef.current = 'MOCK';
          setMode('MOCK');
          reconnectTimer = window.setTimeout(connect, 2500);
        };
      } catch (err) {
        pushFrontendLog(
          'ERROR',
          'WS_CLIENT',
          'useNanoTickStream.ts',
          369,
          `WebSocket init failed: ${err instanceof Error ? err.message : 'unknown'}`
        );
        modeRef.current = 'MOCK';
        setMode('MOCK');
        reconnectTimer = window.setTimeout(connect, 2500);
      }
    };

    // If initial WS hasn't connected within 600ms, immediately activate Mock Fallback
    mockFallbackTimer = window.setTimeout(() => {
      if (!unmounted && modeRef.current === 'CONNECTING') {
        modeRef.current = 'MOCK';
        setMode('MOCK');
        pushFrontendLog(
          'INFO',
          'MOCK_ENGINE',
          'useNanoTickStream.ts',
          384,
          'Backend WS unreachable; running deterministic local mock simulation'
        );
      }
    }, 600);

    connect();

    // Mock simulation ticker (~10 Hz when in MOCK mode)
    const mockInterval = window.setInterval(() => {
      if (unmounted || modeRef.current === 'LIVE') return;
      const next = stepMockFrame(mockStateRef.current);
      setFrame(next);
      appendHistory(next);
      mergeAudits(next.audits);
    }, 100);

    return () => {
      unmounted = true;
      if (reconnectTimer) window.clearTimeout(reconnectTimer);
      if (mockFallbackTimer) window.clearTimeout(mockFallbackTimer);
      window.clearInterval(mockInterval);
      wsRef.current?.close();
    };
  }, [appendHistory, mergeAudits, pushFrontendLog]);

  const sendControl = useCallback(
    (update: ControlUpdate) => {
      if (update.inject_seq_gap) {
        mockStateRef.current.seqGaps += 1;
        const gapEntry: AuditEntry = {
          ts: Date.now() * 1_000_000,
          id: mockStateRef.current.nextOrderId++,
          kind: 'SEQ_GAP',
          side: 'BUY',
          price: Number((mockStateRef.current.midTicks * 0.01).toFixed(2)),
          qty: 0,
          reason: 'SEQUENCE_GAP_DETECTED',
        };
        mockStateRef.current.audits.unshift(gapEntry);
        if (modeRef.current !== 'LIVE') {
          mergeAudits([gapEntry]);
          pushFrontendLog('WARN', 'FEED_HANDLER', 'useNanoTickStream.ts', 440, 'Simulated sequence gap injected');
        }
      }
      if (update.reset_stats) {
        mockStateRef.current.realizedPnl = 0;
        mockStateRef.current.messagesProcessed = 0;
        mockStateRef.current.seqGaps = 0;
        mockStateRef.current.ordersAccepted = 0;
        mockStateRef.current.ordersRejected = 0;
        mockStateRef.current.audits = [];
        seenAuditsRef.current.clear();
        setSessionAudits([]);
        setHistory([]);
        pushFrontendLog('INFO', 'SESSION', 'useNanoTickStream.ts', 453, 'Session telemetry & audit stats reset');
      }

      const { inject_seq_gap: _ig, reset_stats: _rs, ...paramFields } = update;
      if (Object.keys(paramFields).length > 0) {
        setLocalParams((prev) => {
          const merged = { ...prev, ...paramFields };
          mockStateRef.current.params = merged;
          return merged;
        });
      }

      const payload = JSON.stringify(update);
      const ws = wsRef.current;
      if (ws && ws.readyState === WebSocket.OPEN) {
        ws.send(payload);
      } else {
        fetch(API_URL, {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: payload,
        })
          .then((res) => {
            if (!res.ok) {
              pushFrontendLog(
                'ERROR',
                'REST_CONTROL',
                'useNanoTickStream.ts',
                427,
                `POST ${API_URL} returned HTTP ${res.status}`
              );
            }
          })
          .catch((err) => {
            if (modeRef.current === 'LIVE') {
              pushFrontendLog(
                'ERROR',
                'REST_CONTROL',
                'useNanoTickStream.ts',
                436,
                `REST control request failed: ${err instanceof Error ? err.message : 'network error'}`
              );
            }
          });
      }
    },
    [pushFrontendLog]
  );

  const systemLogs = useMemo<SystemLogEntry[]>(() => {
    const backendLogs = (frame.logs ?? []).map((l) => ({ ...l, source: 'BACKEND' as const }));
    return [...backendLogs, ...frontendLogs]
      .sort((a, b) => b.ts - a.ts)
      .slice(0, 40);
  }, [frame.logs, frontendLogs]);

  return {
    mode,
    frame,
    history,
    params: localParams,
    sessionAudits,
    systemLogs,
    sendControl,
  };
}
