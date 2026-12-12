import React from 'react';
import { Activity, Cpu, Pause, Play, Zap } from 'lucide-react';
import type { ConnectionMode, ControlUpdate, StrategyParams, TelemetryFrame } from '../types/telemetry';

interface HeaderBarProps {
  mode: ConnectionMode;
  frame: TelemetryFrame;
  params: StrategyParams;
  onControl: (update: ControlUpdate) => void;
}

export const HeaderBar: React.FC<HeaderBarProps> = ({ mode, frame, params, onControl }) => {
  const isLive = mode === 'LIVE';

  return (
    <header className="flex flex-wrap items-center justify-between gap-4 border-b border-slate-800/80 bg-[#0b111c] px-5 py-3">
      {/* Brand & Instrument */}
      <div className="flex items-center gap-4">
        <div className="flex items-center gap-2.5">
          <div className="flex h-8 w-8 items-center justify-center rounded-md border border-cyan-500/30 bg-cyan-500/10 text-cyan-400">
            <Cpu className="h-4 w-4" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="text-sm font-bold tracking-wider text-slate-100">NANOTICK</span>
              <span className="rounded bg-slate-800 px-1.5 py-0.5 font-mono-num text-[10px] font-semibold text-cyan-400">
                C++20 // SPSC
              </span>
            </div>
            <p className="text-[11px] text-slate-400">Avellaneda-Stoikov Tick-to-Trade Engine</p>
          </div>
        </div>

        <div className="hidden h-7 w-px bg-slate-800 md:block" />

        <div className="hidden items-center gap-3 md:flex">
          <div className="rounded border border-slate-800 bg-[#070b12] px-2.5 py-1">
            <span className="text-[10px] uppercase tracking-wider text-slate-500">Symbol </span>
            <span className="font-mono-num text-xs font-semibold text-slate-200">SIM-EQUITY</span>
          </div>
          <div className="rounded border border-slate-800 bg-[#070b12] px-2.5 py-1">
            <span className="text-[10px] uppercase tracking-wider text-slate-500">Mid </span>
            <span className="font-mono-num text-xs font-semibold text-emerald-400">
              ${frame.mid_price.toFixed(2)}
            </span>
          </div>
          <div className="rounded border border-slate-800 bg-[#070b12] px-2.5 py-1">
            <span className="text-[10px] uppercase tracking-wider text-slate-500">Spread </span>
            <span className="font-mono-num text-xs font-semibold text-slate-200">
              {frame.spread_ticks} tk
            </span>
          </div>
          <div className="rounded border border-slate-800 bg-[#070b12] px-2.5 py-1">
            <span className="text-[10px] uppercase tracking-wider text-slate-500">Msgs </span>
            <span className="font-mono-num text-xs font-semibold text-slate-200">
              {frame.messages_processed.toLocaleString()}
            </span>
          </div>
        </div>
      </div>

      {/* Controls & Connection Status */}
      <div className="flex items-center gap-2.5">
        <button
          type="button"
          onClick={() => onControl({ volatility_shock: !params.volatility_shock })}
          className={`flex items-center gap-1.5 rounded border px-3 py-1.5 text-xs font-semibold transition ${
            params.volatility_shock
              ? 'border-amber-500/60 bg-amber-500/20 text-amber-300 shadow-[0_0_12px_rgba(245,158,11,0.2)]'
              : 'border-slate-700 bg-slate-800/70 text-slate-300 hover:border-slate-600 hover:text-white'
          }`}
        >
          <Zap className="h-3.5 w-3.5" />
          {params.volatility_shock ? 'VOL SHOCK: ON' : 'VOL SHOCK'}
        </button>

        <button
          type="button"
          onClick={() => onControl({ feed_running: !params.feed_running })}
          className={`flex items-center gap-1.5 rounded border px-3 py-1.5 text-xs font-semibold transition ${
            params.feed_running
              ? 'border-emerald-500/40 bg-emerald-500/15 text-emerald-300 hover:bg-emerald-500/25'
              : 'border-rose-500/40 bg-rose-500/15 text-rose-300 hover:bg-rose-500/25'
          }`}
        >
          {params.feed_running ? <Pause className="h-3.5 w-3.5" /> : <Play className="h-3.5 w-3.5" />}
          {params.feed_running ? 'PAUSE FEED' : 'START FEED'}
        </button>

        <div
          className={`flex items-center gap-2 rounded border px-3 py-1.5 text-xs font-semibold ${
            isLive
              ? 'border-emerald-500/40 bg-emerald-500/10 text-emerald-400'
              : 'border-amber-500/40 bg-amber-500/10 text-amber-300'
          }`}
          title={
            isLive
              ? 'Connected to live C++20 WebSocket telemetry server'
              : 'Backend offline — running deterministic local mock simulation'
          }
        >
          <span
            className={`h-2 w-2 rounded-full ${
              isLive ? 'animate-pulse bg-emerald-400' : 'bg-amber-400'
            }`}
          />
          <Activity className="h-3.5 w-3.5" />
          <span>{isLive ? 'LIVE C++20' : mode === 'CONNECTING' ? 'CONNECTING' : 'MOCK FALLBACK'}</span>
        </div>
      </div>
    </header>
  );
};
