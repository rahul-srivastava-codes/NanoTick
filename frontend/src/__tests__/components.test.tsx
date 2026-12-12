import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { LatencyTelemetry } from '../components/LatencyTelemetry';
import { OrderBookLadder } from '../components/OrderBookLadder';
import { PnLInventoryCharts } from '../components/PnLInventoryCharts';
import { RiskAuditLog } from '../components/RiskAuditLog';
import { StrategyControlPanel } from '../components/StrategyControlPanel';
import { SystemDiagnosticsLog } from '../components/SystemDiagnosticsLog';
import type { AuditEntry, HistoryPoint, StrategyParams, SystemLogEntry, TelemetryFrame } from '../types/telemetry';

const sampleParams: StrategyParams = {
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

const sampleAudits: AuditEntry[] = [
  { ts: 300, id: 1003, kind: 'SEQ_GAP', side: 'BUY', price: 100.0, qty: 0, reason: 'SEQUENCE_GAP_DETECTED' },
  { ts: 200, id: 1002, kind: 'REJECT', side: 'SELL', price: 100.04, qty: 60, reason: 'MAX_ORDER_SIZE_EXCEEDED' },
  { ts: 100, id: 1001, kind: 'FILL', side: 'BUY', price: 99.98, qty: 15, reason: 'NONE' },
];

const sampleFrame: TelemetryFrame = {
  timestamp_ns: 1000000,
  messages_processed: 42500,
  seq_gaps: 1,
  best_bid: 99.98,
  best_ask: 100.02,
  mid_price: 100.0,
  reservation_price: 99.99,
  spread_ticks: 4,
  mm_bid: 99.98,
  mm_ask: 100.02,
  mm_bid_size: 15,
  mm_ask_size: 15,
  inventory: 15,
  realized_pnl: 12.5,
  unrealized_pnl: 3.25,
  total_pnl: 15.75,
  volatility: 1.12,
  imbalance: 0.22,
  active_orders: 120,
  slab_used_orders: 120,
  slab_cap_orders: 65536,
  latency: {
    p50_ns: 280,
    p99_ns: 780,
    p999_ns: 1320,
    min_ns: 70,
    max_ns: 4500,
    msg_per_sec: 25400,
  },
  risk: { orders_accepted: 5000, orders_rejected: 3 },
  queues: { feed_to_book_pct: 2.5, book_to_risk_pct: 1.1, risk_to_book_pct: 0.5 },
  params: sampleParams,
  bids: [
    { price: 99.98, volume: 45, orders: 3, is_mm: true },
    { price: 99.97, volume: 60, orders: 4, is_mm: false },
  ],
  asks: [
    { price: 100.02, volume: 40, orders: 2, is_mm: true },
    { price: 100.03, volume: 70, orders: 5, is_mm: false },
  ],
  audits: sampleAudits,
};

const sampleHistory: HistoryPoint[] = [
  { idx: 1, label: '12:00:01', p50: 240, p99: 700, p999: 1200, pnl: 5.0, inventory: 10, midPrice: 99.99 },
  { idx: 2, label: '12:00:02', p50: 280, p99: 780, p999: 1320, pnl: 15.75, inventory: 15, midPrice: 100.0 },
];

describe('NanoTick Institutional Dashboard Components', () => {
  it('renders L2 OrderBookLadder with MM markers and cumulative depth', () => {
    render(<OrderBookLadder frame={sampleFrame} />);
    expect(screen.getByText('L2 Order Book Depth')).toBeInTheDocument();
    expect(screen.getByText('$99.98')).toBeInTheDocument();
    expect(screen.getByText('$100.02')).toBeInTheDocument();
    expect(screen.getAllByText('MM')).toHaveLength(2);
    expect(screen.getByText('105')).toBeInTheDocument(); // 45 + 60 cumulative bid vol
    expect(screen.getByText('110')).toBeInTheDocument(); // 40 + 70 cumulative ask vol
  });

  it('renders LatencyTelemetry percentiles, min/max, seq gaps, and queue utilization', () => {
    render(<LatencyTelemetry frame={sampleFrame} history={sampleHistory} />);
    expect(screen.getByText('280')).toBeInTheDocument();
    expect(screen.getByText('780')).toBeInTheDocument();
    expect(screen.getByText('1,320')).toBeInTheDocument();
    expect(screen.getByText('70 / 4,500 ns')).toBeInTheDocument();
    expect(screen.getByText('25.4k')).toBeInTheDocument();
    expect(screen.getByText('2.5%')).toBeInTheDocument();
  });

  it('renders PnLInventoryCharts totals and inventory exposure', () => {
    render(<PnLInventoryCharts frame={sampleFrame} history={sampleHistory} params={sampleParams} />);
    expect(screen.getByText('+$15.75')).toBeInTheDocument();
    expect(screen.getByText('+15')).toBeInTheDocument();
    expect(screen.getByText('/ ±200')).toBeInTheDocument();
  });

  it('dispatches StrategyControlPanel slider & button actions accurately', () => {
    const onControl = vi.fn();
    render(<StrategyControlPanel params={sampleParams} onControl={onControl} />);

    fireEvent.click(screen.getByText('VOL SHOCK'));
    expect(onControl).toHaveBeenCalledWith({ volatility_shock: true });

    fireEvent.click(screen.getByText('PAUSE FEED'));
    expect(onControl).toHaveBeenCalledWith({ feed_running: false });

    fireEvent.click(screen.getByText('SEQ GAP'));
    expect(onControl).toHaveBeenCalledWith({ inject_seq_gap: true });

    fireEvent.click(screen.getByText('RESET STATS'));
    expect(onControl).toHaveBeenCalledWith({ reset_stats: true });

    const quoteSlider = screen.getByTitle('MM Quote Size');
    fireEvent.change(quoteSlider, { target: { value: '25' } });
    expect(onControl).toHaveBeenCalledWith({ quote_size: 25 });
  });

  it('filters RiskAuditLog by ALL, FILL, REJECT, and SEQ_GAP tabs', () => {
    render(<RiskAuditLog frame={sampleFrame} audits={sampleAudits} />);
    expect(screen.getByText('MAX_ORDER_SIZE_EXCEEDED')).toBeInTheDocument();
    expect(screen.getByText('SEQUENCE_GAP_DETECTED')).toBeInTheDocument();
    expect(screen.getByText('EXECUTED')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'REJECT' }));
    expect(screen.getByText('MAX_ORDER_SIZE_EXCEEDED')).toBeInTheDocument();
    expect(screen.queryByText('EXECUTED')).not.toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'SEQ_GAP' }));
    expect(screen.getByText('SEQUENCE_GAP_DETECTED')).toBeInTheDocument();
    expect(screen.queryByText('MAX_ORDER_SIZE_EXCEEDED')).not.toBeInTheDocument();
  });

  it('filters SystemDiagnosticsLog by severity and shows file/line context', () => {
    const logs: SystemLogEntry[] = [
      { ts: 1, level: 'INFO', section: 'ENGINE', file: 'engine.hpp', line: 77, msg: 'Started' },
      { ts: 2, level: 'WARN', section: 'FEED_HANDLER', file: 'engine.hpp', line: 192, msg: 'Seq gap' },
      { ts: 3, level: 'ERROR', section: 'SLAB_POOL', file: 'engine.hpp', line: 262, msg: 'Slab full' },
    ];
    render(<SystemDiagnosticsLog logs={logs} />);
    expect(screen.getByText('[engine.hpp:262]')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'ERROR+' }));
    expect(screen.getByText('Slab full')).toBeInTheDocument();
    expect(screen.queryByText('Started')).not.toBeInTheDocument();
    expect(screen.queryByText('Seq gap')).not.toBeInTheDocument();
  });
});
