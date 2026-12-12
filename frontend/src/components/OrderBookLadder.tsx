import React from 'react';
import { Layers } from 'lucide-react';
import type { TelemetryFrame } from '../types/telemetry';

interface OrderBookLadderProps {
  frame: TelemetryFrame;
}

export const OrderBookLadder: React.FC<OrderBookLadderProps> = ({ frame }) => {
  const rawAsks = [...frame.asks].slice(0, 10);
  const rawBids = [...frame.bids].slice(0, 10);

  // Compute cumulative depth from inside-out (best -> outer)
  let askCum = 0;
  const asksWithCum = rawAsks
    .map((a) => {
      askCum += a.volume;
      return { ...a, cum: askCum };
    })
    .reverse();

  let bidCum = 0;
  const bidsWithCum = rawBids.map((b) => {
    bidCum += b.volume;
    return { ...b, cum: bidCum };
  });

  const maxCum = Math.max(1, askCum, bidCum);

  const isMmAskPrice = (px: number, isMmFlag: boolean) =>
    isMmFlag || (frame.mm_ask > 0 && Math.abs(px - frame.mm_ask) < 0.005);

  const isMmBidPrice = (px: number, isMmFlag: boolean) =>
    isMmFlag || (frame.mm_bid > 0 && Math.abs(px - frame.mm_bid) < 0.005);

  return (
    <section className="flex h-full flex-col rounded-lg border border-slate-800/80 bg-[#0d131f]">
      {/* Header */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-slate-800/80 px-4 py-2.5">
        <div className="flex items-center gap-2">
          <Layers className="h-4 w-4 text-cyan-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            L2 Order Book Depth
          </h2>
        </div>
        <div className="flex items-center gap-2 font-mono-num text-[11px]">
          <span className="rounded bg-cyan-500/15 px-1.5 py-0.5 text-cyan-300">
            MM BID ${frame.mm_bid.toFixed(2)} ({frame.mm_bid_size})
          </span>
          <span className="rounded bg-amber-500/15 px-1.5 py-0.5 text-amber-300">
            MM ASK ${frame.mm_ask.toFixed(2)} ({frame.mm_ask_size})
          </span>
        </div>
      </div>

      {/* Column Headers */}
      <div className="grid grid-cols-12 border-b border-slate-800/60 bg-[#090e17] px-4 py-1.5 text-[10px] font-semibold uppercase tracking-wider text-slate-500">
        <span className="col-span-4">Price</span>
        <span className="col-span-3 text-right">Volume</span>
        <span className="col-span-2 text-right">Ords</span>
        <span className="col-span-3 text-right">Cum Vol</span>
      </div>

      {/* Asks */}
      <div className="flex flex-1 flex-col justify-end divide-y divide-slate-800/30 px-2 py-1">
        {asksWithCum.map((lvl) => {
          const pct = Math.min(100, (lvl.cum / maxCum) * 100);
          const hasMm = isMmAskPrice(lvl.price, lvl.is_mm);
          return (
            <div
              key={`ask-${lvl.price}`}
              className={`relative grid grid-cols-12 items-center rounded px-2 py-1 font-mono-num text-xs ${
                hasMm ? 'bg-amber-500/5 ring-1 ring-amber-400/50' : ''
              }`}
            >
              <div
                className="pointer-events-none absolute inset-y-0.5 right-0 rounded-sm bg-rose-500/15 transition-all duration-100"
                style={{ width: `${pct}%` }}
              />
              <span className="relative z-10 col-span-4 flex items-center gap-1.5 font-semibold text-rose-400">
                ${lvl.price.toFixed(2)}
                {hasMm && (
                  <span className="rounded bg-amber-500/25 px-1 py-0.2 text-[9px] font-bold text-amber-300">
                    MM
                  </span>
                )}
              </span>
              <span className="relative z-10 col-span-3 text-right text-slate-200">
                {lvl.volume.toLocaleString()}
              </span>
              <span className="relative z-10 col-span-2 text-right text-slate-400">
                {lvl.orders}
              </span>
              <span className="relative z-10 col-span-3 text-right text-[11px] text-rose-300/80">
                {lvl.cum.toLocaleString()}
              </span>
            </div>
          );
        })}
      </div>

      {/* Spread & Reservation Banner */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-y border-slate-800 bg-[#080c14] px-4 py-2 font-mono-num text-[11px]">
        <div>
          <span className="text-slate-500">SPREAD </span>
          <span className="font-bold text-slate-100">
            ${((frame.best_ask - frame.best_bid) || 0).toFixed(2)} ({frame.spread_ticks} tk)
          </span>
        </div>
        <div>
          <span className="text-slate-500">RESV </span>
          <span className="font-bold text-cyan-400">${frame.reservation_price.toFixed(2)}</span>
        </div>
        <div>
          <span className="text-slate-500">IMB </span>
          <span
            className={`font-bold ${
              frame.imbalance >= 0 ? 'text-emerald-400' : 'text-rose-400'
            }`}
          >
            {frame.imbalance >= 0 ? '+' : ''}
            {(frame.imbalance * 100).toFixed(1)}%
          </span>
        </div>
      </div>

      {/* Bids */}
      <div className="flex flex-1 flex-col divide-y divide-slate-800/30 px-2 py-1">
        {bidsWithCum.map((lvl) => {
          const pct = Math.min(100, (lvl.cum / maxCum) * 100);
          const hasMm = isMmBidPrice(lvl.price, lvl.is_mm);
          return (
            <div
              key={`bid-${lvl.price}`}
              className={`relative grid grid-cols-12 items-center rounded px-2 py-1 font-mono-num text-xs ${
                hasMm ? 'bg-cyan-500/5 ring-1 ring-cyan-400/50' : ''
              }`}
            >
              <div
                className="pointer-events-none absolute inset-y-0.5 right-0 rounded-sm bg-emerald-500/15 transition-all duration-100"
                style={{ width: `${pct}%` }}
              />
              <span className="relative z-10 col-span-4 flex items-center gap-1.5 font-semibold text-emerald-400">
                ${lvl.price.toFixed(2)}
                {hasMm && (
                  <span className="rounded bg-cyan-500/25 px-1 py-0.2 text-[9px] font-bold text-cyan-300">
                    MM
                  </span>
                )}
              </span>
              <span className="relative z-10 col-span-3 text-right text-slate-200">
                {lvl.volume.toLocaleString()}
              </span>
              <span className="relative z-10 col-span-2 text-right text-slate-400">
                {lvl.orders}
              </span>
              <span className="relative z-10 col-span-3 text-right text-[11px] text-emerald-300/80">
                {lvl.cum.toLocaleString()}
              </span>
            </div>
          );
        })}
      </div>
    </section>
  );
};
