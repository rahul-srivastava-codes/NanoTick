import React from 'react';
import { Sliders, Zap, Play, Pause, AlertTriangle, RotateCcw } from 'lucide-react';
import type { ControlUpdate, StrategyParams } from '../types/telemetry';

interface StrategyControlPanelProps {
  params: StrategyParams;
  onControl: (update: ControlUpdate) => void;
}

export const StrategyControlPanel: React.FC<StrategyControlPanelProps> = ({
  params,
  onControl,
}) => {
  return (
    <section className="flex flex-col gap-3 rounded-lg border border-slate-800/80 bg-[#0d131f] p-4">
      <div className="flex items-center justify-between">
        <div className="flex items-center gap-2">
          <Sliders className="h-4 w-4 text-amber-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            Avellaneda-Stoikov &amp; Risk Controls
          </h2>
        </div>
        <span className="rounded bg-slate-800 px-2 py-0.5 font-mono-num text-[10px] text-slate-400">
          LIVE SPSC DISPATCH
        </span>
      </div>

      {/* Sliders */}
      <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-2">
        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Risk Aversion (γ)</span>
            <span className="font-mono-num font-bold text-cyan-400">
              {params.gamma.toFixed(2)}
            </span>
          </div>
          <input
            type="range"
            min={0.01}
            max={0.5}
            step={0.01}
            value={params.gamma}
            onChange={(e) => onControl({ gamma: parseFloat(e.target.value) })}
            className="mt-1.5 w-full accent-cyan-400"
          />
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>0.01</span>
            <span>0.50</span>
          </div>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Liquidity Intensity (κ)</span>
            <span className="font-mono-num font-bold text-cyan-400">
              {(params.kappa ?? 1.5).toFixed(1)}
            </span>
          </div>
          <input
            type="range"
            min={0.2}
            max={5.0}
            step={0.1}
            value={params.kappa ?? 1.5}
            onChange={(e) => onControl({ kappa: parseFloat(e.target.value) })}
            className="mt-1.5 w-full accent-cyan-400"
          />
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>0.2 (Wide)</span>
            <span>5.0 (Tight)</span>
          </div>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Base Spread (ticks)</span>
            <span className="font-mono-num font-bold text-cyan-400">
              {params.base_spread_ticks} tk (${(params.base_spread_ticks * 0.01).toFixed(2)})
            </span>
          </div>
          <input
            type="range"
            min={2}
            max={20}
            step={1}
            value={params.base_spread_ticks}
            onChange={(e) => onControl({ base_spread_ticks: parseInt(e.target.value, 10) })}
            className="mt-1.5 w-full accent-cyan-400"
          />
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>2 tk</span>
            <span>20 tk</span>
          </div>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Max Inventory Limit</span>
            <span className="font-mono-num font-bold text-amber-400">
              ±{params.max_inventory}
            </span>
          </div>
          <input
            type="range"
            min={20}
            max={1000}
            step={10}
            value={params.max_inventory}
            onChange={(e) => onControl({ max_inventory: parseInt(e.target.value, 10) })}
            className="mt-1.5 w-full accent-amber-400"
          />
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>±20</span>
            <span>±1000</span>
          </div>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Quote Size / Max Order</span>
            <span className="font-mono-num font-bold text-slate-200">
              {params.quote_size ?? 15} / {params.max_order_size}
            </span>
          </div>
          <div className="mt-1.5 grid grid-cols-2 gap-2">
            <input
              type="range"
              min={1}
              max={100}
              step={1}
              title="MM Quote Size"
              value={params.quote_size ?? 15}
              onChange={(e) => onControl({ quote_size: parseInt(e.target.value, 10) })}
              className="w-full accent-cyan-400"
            />
            <input
              type="range"
              min={5}
              max={100}
              step={1}
              title="Risk Max Order Size"
              value={params.max_order_size}
              onChange={(e) => onControl({ max_order_size: parseInt(e.target.value, 10) })}
              className="w-full accent-rose-400"
            />
          </div>
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>Quote Qty</span>
            <span>Risk Cap</span>
          </div>
        </div>

        <div className="rounded border border-slate-800/80 bg-[#080c14] p-2.5">
          <div className="flex items-center justify-between text-xs">
            <span className="text-slate-300">Max Orders/Sec Throttle</span>
            <span className="font-mono-num font-bold text-emerald-400">
              {params.max_orders_per_sec.toLocaleString()}
            </span>
          </div>
          <input
            type="range"
            min={10}
            max={100000}
            step={500}
            value={params.max_orders_per_sec}
            onChange={(e) => onControl({ max_orders_per_sec: parseInt(e.target.value, 10) })}
            className="mt-1.5 w-full accent-emerald-400"
          />
          <div className="mt-0.5 flex justify-between text-[10px] text-slate-500">
            <span>10 /s</span>
            <span>100k /s</span>
          </div>
        </div>
      </div>

      {/* Action Toggles & Fault Injection */}
      <div className="grid grid-cols-2 gap-2 sm:grid-cols-4">
        <button
          type="button"
          onClick={() => onControl({ volatility_shock: !params.volatility_shock })}
          className={`flex items-center justify-center gap-1.5 rounded border py-2 text-[11px] font-bold transition ${
            params.volatility_shock
              ? 'border-amber-500/60 bg-amber-500/20 text-amber-300'
              : 'border-slate-700 bg-[#080c14] text-slate-300 hover:border-amber-500/40'
          }`}
        >
          <Zap className="h-3.5 w-3.5" />
          {params.volatility_shock ? 'SHOCK ON' : 'VOL SHOCK'}
        </button>

        <button
          type="button"
          onClick={() => onControl({ feed_running: !params.feed_running })}
          className={`flex items-center justify-center gap-1.5 rounded border py-2 text-[11px] font-bold transition ${
            params.feed_running
              ? 'border-emerald-500/40 bg-emerald-500/15 text-emerald-300 hover:bg-emerald-500/25'
              : 'border-rose-500/40 bg-rose-500/15 text-rose-300 hover:bg-rose-500/25'
          }`}
        >
          {params.feed_running ? <Pause className="h-3.5 w-3.5" /> : <Play className="h-3.5 w-3.5" />}
          {params.feed_running ? 'PAUSE FEED' : 'START FEED'}
        </button>

        <button
          type="button"
          onClick={() => onControl({ inject_seq_gap: true })}
          className="flex items-center justify-center gap-1.5 rounded border border-slate-700 bg-[#080c14] py-2 text-[11px] font-bold text-amber-300 transition hover:border-amber-500/50 hover:bg-amber-500/10"
          title="Inject simulated wire sequence gap into FeedParser"
        >
          <AlertTriangle className="h-3.5 w-3.5" />
          SEQ GAP
        </button>

        <button
          type="button"
          onClick={() => onControl({ reset_stats: true })}
          className="flex items-center justify-center gap-1.5 rounded border border-slate-700 bg-[#080c14] py-2 text-[11px] font-bold text-slate-300 transition hover:border-cyan-500/50 hover:text-cyan-300"
          title="Reset latency histogram, PnL, and audit counters"
        >
          <RotateCcw className="h-3.5 w-3.5" />
          RESET STATS
        </button>
      </div>
    </section>
  );
};
