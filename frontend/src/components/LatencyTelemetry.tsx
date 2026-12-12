import React, { useState } from 'react';
import { Gauge, Cpu } from 'lucide-react';
import type { HistoryPoint, TelemetryFrame } from '../types/telemetry';

interface LatencyTelemetryProps {
  frame: TelemetryFrame;
  history: HistoryPoint[];
}

function buildPolyline(
  points: HistoryPoint[],
  accessor: (p: HistoryPoint) => number,
  width: number,
  height: number,
  maxY: number
): string {
  if (points.length < 2) return '';
  const safeMax = Math.max(1, maxY);
  return points
    .map((pt, i) => {
      const x = (i / (points.length - 1)) * width;
      const y = height - Math.min(1, Math.max(0, accessor(pt) / safeMax)) * (height - 12) - 6;
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(' ');
}

export const LatencyTelemetry: React.FC<LatencyTelemetryProps> = ({ frame, history }) => {
  const [hoverIdx, setHoverIdx] = useState<number | null>(null);
  const { latency, queues } = frame;
  const maxLat = Math.max(500, ...history.map((h) => Math.max(h.p999, h.p99, h.p50)));

  const W = 540;
  const H = 135;

  const p50Line = buildPolyline(history, (h) => h.p50, W, H, maxLat);
  const p99Line = buildPolyline(history, (h) => h.p99, W, H, maxLat);
  const p999Line = buildPolyline(history, (h) => h.p999, W, H, maxLat);

  const slabPct =
    frame.slab_cap_orders > 0
      ? ((frame.slab_used_orders / frame.slab_cap_orders) * 100).toFixed(2)
      : '0.00';

  const hovered =
    hoverIdx !== null && hoverIdx >= 0 && hoverIdx < history.length ? history[hoverIdx] : null;
  const hoverX =
    hovered && history.length > 1 ? (hoverIdx! / (history.length - 1)) * W : 0;

  return (
    <section className="flex flex-col gap-3 rounded-lg border border-slate-800/80 bg-[#0d131f] p-4">
      {/* Section Header */}
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div className="flex items-center gap-2">
          <Gauge className="h-4 w-4 text-cyan-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            Sub-Microsecond Wire-to-Order Telemetry
          </h2>
        </div>
        <div className="flex flex-wrap items-center gap-3 font-mono-num text-[11px] text-slate-400">
          <span>
            Min/Max:{' '}
            <strong className="text-slate-200">
              {latency.min_ns.toLocaleString()} / {latency.max_ns.toLocaleString()} ns
            </strong>
          </span>
          <span>
            Seq Gaps:{' '}
            <strong className={frame.seq_gaps > 0 ? 'text-rose-400' : 'text-emerald-400'}>
              {frame.seq_gaps}
            </strong>
          </span>
          <span>
            Slab: <strong className="text-slate-200">{frame.slab_used_orders}</strong> /{' '}
            {frame.slab_cap_orders.toLocaleString()} ({slabPct}%)
          </span>
        </div>
      </div>

      {/* KPI Cards */}
      <div className="grid grid-cols-2 gap-2.5 sm:grid-cols-4">
        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            p50 Latency
          </div>
          <div className="mt-1 font-mono-num text-lg font-bold text-cyan-400">
            {latency.p50_ns.toLocaleString()}{' '}
            <span className="text-xs font-normal text-slate-400">ns</span>
          </div>
        </div>

        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            p99 Latency
          </div>
          <div className="mt-1 font-mono-num text-lg font-bold text-amber-400">
            {latency.p99_ns.toLocaleString()}{' '}
            <span className="text-xs font-normal text-slate-400">ns</span>
          </div>
        </div>

        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            p99.9 Tail
          </div>
          <div className="mt-1 font-mono-num text-lg font-bold text-rose-400">
            {latency.p999_ns.toLocaleString()}{' '}
            <span className="text-xs font-normal text-slate-400">ns</span>
          </div>
        </div>

        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            Throughput
          </div>
          <div className="mt-1 font-mono-num text-lg font-bold text-emerald-400">
            {latency.msg_per_sec >= 1000
              ? `${(latency.msg_per_sec / 1000).toFixed(1)}k`
              : latency.msg_per_sec}{' '}
            <span className="text-xs font-normal text-slate-400">msg/s</span>
          </div>
        </div>
      </div>

      {/* Rolling Latency Chart with Interactive Crosshair */}
      <div className="relative rounded border border-slate-800/80 bg-[#080c14] p-2.5">
        <div className="mb-1.5 flex flex-wrap items-center justify-between gap-2 text-[10px] text-slate-400">
          <div className="flex items-center gap-3 font-mono-num">
            <span className="flex items-center gap-1 text-cyan-400">
              <span className="h-2 w-2 rounded-full bg-cyan-400" /> p50
            </span>
            <span className="flex items-center gap-1 text-amber-400">
              <span className="h-2 w-2 rounded-full bg-amber-400" /> p99
            </span>
            <span className="flex items-center gap-1 text-rose-400">
              <span className="h-2 w-2 rounded-full bg-rose-400" /> p99.9
            </span>
          </div>
          {hovered ? (
            <span className="font-mono-num text-slate-200">
              [{hovered.label}] p50={hovered.p50}ns | p99={hovered.p99}ns | p99.9={hovered.p999}ns
            </span>
          ) : (
            <span className="font-mono-num">Max Scale: {maxLat.toLocaleString()} ns</span>
          )}
        </div>
        <svg
          viewBox={`0 0 ${W} ${H}`}
          className="h-32 w-full cursor-crosshair overflow-visible"
          onMouseMove={(e) => {
            if (history.length < 2) return;
            const rect = e.currentTarget.getBoundingClientRect();
            const frac = Math.min(1, Math.max(0, (e.clientX - rect.left) / rect.width));
            setHoverIdx(Math.round(frac * (history.length - 1)));
          }}
          onMouseLeave={() => setHoverIdx(null)}
        >
          {[0.25, 0.5, 0.75].map((frac) => (
            <line
              key={frac}
              x1={0}
              y1={H * frac}
              x2={W}
              y2={H * frac}
              stroke="#1e293b"
              strokeDasharray="3 3"
              strokeWidth={1}
            />
          ))}
          {p999Line && (
            <polyline fill="none" stroke="#f43f5e" strokeWidth={1.6} strokeOpacity={0.85} points={p999Line} />
          )}
          {p99Line && (
            <polyline fill="none" stroke="#f59e0b" strokeWidth={1.8} points={p99Line} />
          )}
          {p50Line && (
            <polyline fill="none" stroke="#06b6d4" strokeWidth={2.0} points={p50Line} />
          )}
          {hovered && (
            <line
              x1={hoverX}
              y1={0}
              x2={hoverX}
              y2={H}
              stroke="#64748b"
              strokeDasharray="2 2"
              strokeWidth={1}
            />
          )}
        </svg>
      </div>

      {/* SPSC Ring Buffer Utilization */}
      <div className="space-y-1.5">
        <div className="flex items-center gap-1.5 text-[10px] font-semibold uppercase tracking-wider text-slate-400">
          <Cpu className="h-3 w-3 text-cyan-400" />
          Lock-Free SPSC Queue Utilization
        </div>
        <div className="grid grid-cols-3 gap-2.5">
          {[
            { label: 'Feed → Book', val: queues.feed_to_book_pct },
            { label: 'Book → Risk', val: queues.book_to_risk_pct },
            { label: 'Risk → Book', val: queues.risk_to_book_pct },
          ].map((q) => (
            <div key={q.label} className="rounded border border-slate-800/80 bg-[#080c14] p-2">
              <div className="flex items-center justify-between text-[10px] text-slate-400">
                <span>{q.label}</span>
                <span className="font-mono-num text-slate-200">{q.val.toFixed(1)}%</span>
              </div>
              <div className="mt-1.5 h-1.5 w-full overflow-hidden rounded-full bg-slate-800">
                <div
                  className={`h-full transition-all duration-150 ${
                    q.val > 75 ? 'bg-rose-500' : q.val > 40 ? 'bg-amber-400' : 'bg-cyan-400'
                  }`}
                  style={{ width: `${Math.min(100, Math.max(2, q.val))}%` }}
                />
              </div>
            </div>
          ))}
        </div>
      </div>
    </section>
  );
};
