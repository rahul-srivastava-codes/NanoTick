import React, { useState } from 'react';
import { TrendingUp } from 'lucide-react';
import type { HistoryPoint, StrategyParams, TelemetryFrame } from '../types/telemetry';

interface PnLInventoryChartsProps {
  frame: TelemetryFrame;
  history: HistoryPoint[];
  params: StrategyParams;
}

function buildSignedPolyline(
  points: HistoryPoint[],
  accessor: (p: HistoryPoint) => number,
  width: number,
  height: number,
  minVal: number,
  maxVal: number
): string {
  if (points.length < 2) return '';
  const span = Math.max(1e-6, maxVal - minVal);
  return points
    .map((pt, i) => {
      const x = (i / (points.length - 1)) * width;
      const norm = (accessor(pt) - minVal) / span;
      const y = height - Math.min(1, Math.max(0, norm)) * (height - 12) - 6;
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(' ');
}

export const PnLInventoryCharts: React.FC<PnLInventoryChartsProps> = ({
  frame,
  history,
  params,
}) => {
  const [hoverIdx, setHoverIdx] = useState<number | null>(null);
  const W = 280;
  const H = 105;

  const pnlVals = history.map((h) => h.pnl);
  const pnlMin = Math.min(0, ...(pnlVals.length ? pnlVals : [0]), frame.total_pnl);
  const pnlMax = Math.max(10, ...(pnlVals.length ? pnlVals : [10]), frame.total_pnl);
  const pnlPoints = buildSignedPolyline(history, (h) => h.pnl, W, H, pnlMin, pnlMax);
  const pnlZeroY = H - ((0 - pnlMin) / Math.max(1e-6, pnlMax - pnlMin)) * (H - 12) - 6;

  const maxInvBound = Math.max(20, params.max_inventory);
  const invPoints = buildSignedPolyline(
    history,
    (h) => h.inventory,
    W,
    H,
    -maxInvBound,
    maxInvBound
  );

  const pnlPositive = frame.total_pnl >= 0;
  const hovered =
    hoverIdx !== null && hoverIdx >= 0 && hoverIdx < history.length ? history[hoverIdx] : null;
  const hoverX =
    hovered && history.length > 1 ? (hoverIdx! / (history.length - 1)) * W : 0;

  const handleMove = (e: React.MouseEvent<SVGSVGElement>) => {
    if (history.length < 2) return;
    const rect = e.currentTarget.getBoundingClientRect();
    const frac = Math.min(1, Math.max(0, (e.clientX - rect.left) / rect.width));
    setHoverIdx(Math.round(frac * (history.length - 1)));
  };

  return (
    <section className="flex flex-col gap-3 rounded-lg border border-slate-800/80 bg-[#0d131f] p-4">
      <div className="flex items-center justify-between">
        <div className="flex items-center gap-2">
          <TrendingUp className="h-4 w-4 text-emerald-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            PnL &amp; Inventory Exposure
          </h2>
        </div>
        <span className="font-mono-num text-[11px] text-slate-400">
          EWMA σ: <strong className="text-slate-200">{frame.volatility.toFixed(3)} tk</strong>
        </span>
      </div>

      {/* Summary Strip */}
      <div className="grid grid-cols-3 gap-2.5">
        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            Total PnL
          </div>
          <div
            className={`mt-1 font-mono-num text-base font-bold ${
              pnlPositive ? 'text-emerald-400' : 'text-rose-400'
            }`}
          >
            {pnlPositive ? '+' : '-'}${Math.abs(frame.total_pnl).toFixed(2)}
          </div>
        </div>

        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            Realized / Unrl
          </div>
          <div className="mt-1 font-mono-num text-xs text-slate-300">
            <span className={frame.realized_pnl >= 0 ? 'text-emerald-400' : 'text-rose-400'}>
              {frame.realized_pnl >= 0 ? '+' : ''}
              {frame.realized_pnl.toFixed(2)}
            </span>{' '}
            /{' '}
            <span className={frame.unrealized_pnl >= 0 ? 'text-cyan-400' : 'text-rose-400'}>
              {frame.unrealized_pnl >= 0 ? '+' : ''}
              {frame.unrealized_pnl.toFixed(2)}
            </span>
          </div>
        </div>

        <div className="rounded border border-slate-800 bg-[#080c14] p-2.5">
          <div className="text-[10px] font-semibold uppercase tracking-wider text-slate-500">
            Net Inventory
          </div>
          <div className="mt-1 font-mono-num text-base font-bold text-slate-100">
            {frame.inventory > 0 ? `+${frame.inventory}` : frame.inventory}{' '}
            <span className="text-[10px] font-normal text-slate-400">
              / ±{params.max_inventory}
            </span>
          </div>
        </div>
      </div>

      {/* Dual Charts with Crosshair */}
      <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-2">
        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="mb-1 flex items-center justify-between text-[10px] text-slate-400">
            <span>Cumulative PnL ($)</span>
            <span className="font-mono-num text-slate-300">
              {hovered
                ? `[${hovered.label}] $${hovered.pnl.toFixed(2)}`
                : `[${pnlMin.toFixed(0)}, ${pnlMax.toFixed(0)}]`}
            </span>
          </div>
          <svg
            viewBox={`0 0 ${W} ${H}`}
            className="h-24 w-full cursor-crosshair overflow-visible"
            onMouseMove={handleMove}
            onMouseLeave={() => setHoverIdx(null)}
          >
            <line
              x1={0}
              y1={pnlZeroY}
              x2={W}
              y2={pnlZeroY}
              stroke="#334155"
              strokeDasharray="3 3"
              strokeWidth={1}
            />
            {pnlPoints && (
              <polyline
                fill="none"
                stroke={pnlPositive ? '#10b981' : '#f43f5e'}
                strokeWidth={2}
                points={pnlPoints}
              />
            )}
            {hovered && (
              <line x1={hoverX} y1={0} x2={hoverX} y2={H} stroke="#64748b" strokeDasharray="2 2" strokeWidth={1} />
            )}
          </svg>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="mb-1 flex items-center justify-between text-[10px] text-slate-400">
            <span>Net Inventory (q)</span>
            <span className="font-mono-num text-slate-300">
              {hovered
                ? `[${hovered.label}] ${hovered.inventory > 0 ? '+' : ''}${hovered.inventory}`
                : `±${maxInvBound}`}
            </span>
          </div>
          <svg
            viewBox={`0 0 ${W} ${H}`}
            className="h-24 w-full cursor-crosshair overflow-visible"
            onMouseMove={handleMove}
            onMouseLeave={() => setHoverIdx(null)}
          >
            <line
              x1={0}
              y1={H / 2}
              x2={W}
              y2={H / 2}
              stroke="#334155"
              strokeDasharray="3 3"
              strokeWidth={1}
            />
            {invPoints && (
              <polyline fill="none" stroke="#38bdf8" strokeWidth={2} points={invPoints} />
            )}
            {hovered && (
              <line x1={hoverX} y1={0} x2={hoverX} y2={H} stroke="#64748b" strokeDasharray="2 2" strokeWidth={1} />
            )}
          </svg>
        </div>
      </div>
    </section>
  );
};
