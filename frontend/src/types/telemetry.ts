export interface L2Level {
  price: number;
  volume: number;
  orders: number;
  is_mm: boolean;
}

export interface LatencyStats {
  p50_ns: number;
  p99_ns: number;
  p999_ns: number;
  min_ns: number;
  max_ns: number;
  msg_per_sec: number;
}

export interface RiskStats {
  orders_accepted: number;
  orders_rejected: number;
}

export interface QueueUtilization {
  feed_to_book_pct: number;
  book_to_risk_pct: number;
  risk_to_book_pct: number;
}

export interface StrategyParams {
  gamma: number;
  kappa: number;
  base_spread_ticks: number;
  max_inventory: number;
  max_order_size: number;
  quote_size: number;
  max_orders_per_sec: number;
  volatility_shock: boolean;
  feed_running: boolean;
}

export interface AuditEntry {
  ts: number;
  id: number;
  kind: 'FILL' | 'REJECT' | 'SEQ_GAP';
  side: 'BUY' | 'SELL';
  price: number;
  qty: number;
  reason: string;
}

export interface SystemLogEntry {
  ts: number;
  level: 'DEBUG' | 'INFO' | 'WARN' | 'ERROR' | 'FATAL';
  section: string;
  file: string;
  line: number;
  msg: string;
  source?: 'BACKEND' | 'FRONTEND';
}

export interface TelemetryFrame {
  timestamp_ns: number;
  messages_processed: number;
  seq_gaps: number;
  best_bid: number;
  best_ask: number;
  mid_price: number;
  reservation_price: number;
  spread_ticks: number;
  mm_bid: number;
  mm_ask: number;
  mm_bid_size: number;
  mm_ask_size: number;
  inventory: number;
  realized_pnl: number;
  unrealized_pnl: number;
  total_pnl: number;
  volatility: number;
  imbalance: number;
  active_orders: number;
  slab_used_orders: number;
  slab_cap_orders: number;
  latency: LatencyStats;
  risk: RiskStats;
  queues: QueueUtilization;
  params: StrategyParams;
  bids: L2Level[];
  asks: L2Level[];
  audits: AuditEntry[];
  logs?: SystemLogEntry[];
}

export interface HistoryPoint {
  idx: number;
  label: string;
  p50: number;
  p99: number;
  p999: number;
  pnl: number;
  inventory: number;
  midPrice: number;
}

export type ConnectionMode = 'LIVE' | 'CONNECTING' | 'MOCK';

export type ControlUpdate = Partial<StrategyParams> & {
  inject_seq_gap?: boolean;
  reset_stats?: boolean;
};
