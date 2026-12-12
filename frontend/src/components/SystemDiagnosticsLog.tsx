import React, { useMemo, useState } from 'react';
import { Terminal } from 'lucide-react';
import type { SystemLogEntry } from '../types/telemetry';

interface SystemDiagnosticsLogProps {
  logs: SystemLogEntry[];
}

type LevelFilter = 'ALL' | 'WARN+' | 'ERROR+';

export const SystemDiagnosticsLog: React.FC<SystemDiagnosticsLogProps> = ({ logs }) => {
  const [filter, setFilter] = useState<LevelFilter>('ALL');

  const counts = useMemo(() => {
    let warns = 0;
    let errors = 0;
    for (const l of logs) {
      if (l.level === 'WARN') warns++;
      if (l.level === 'ERROR' || l.level === 'FATAL') errors++;
    }
    return { warns, errors };
  }, [logs]);

  const filtered = useMemo(() => {
    if (filter === 'ALL') return logs;
    if (filter === 'WARN+') {
      return logs.filter((l) => l.level === 'WARN' || l.level === 'ERROR' || l.level === 'FATAL');
    }
    return logs.filter((l) => l.level === 'ERROR' || l.level === 'FATAL');
  }, [logs, filter]);

  const badgeClass = (lvl: SystemLogEntry['level']) => {
    switch (lvl) {
      case 'FATAL':
      case 'ERROR':
        return 'bg-rose-500/20 text-rose-300 border border-rose-500/40';
      case 'WARN':
        return 'bg-amber-500/20 text-amber-300 border border-amber-500/40';
      case 'DEBUG':
        return 'bg-slate-700/60 text-slate-300';
      default:
        return 'bg-cyan-500/15 text-cyan-300';
    }
  };

  return (
    <section className="flex max-h-[240px] flex-col rounded-lg border border-slate-800/80 bg-[#0d131f]">
      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-slate-800/80 px-4 py-2">
        <div className="flex items-center gap-2">
          <Terminal className="h-4 w-4 text-cyan-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            Engine &amp; Section Failure Trace
          </h2>
          <span className="font-mono-num text-[10px] text-slate-400">
            (Persistent file: <code className="text-slate-300">logs/nanotick_engine.log</code>)
          </span>
        </div>

        <div className="flex items-center gap-3">
          <div className="flex items-center gap-2 font-mono-num text-[11px]">
            <span className="text-amber-400">WARN: {counts.warns}</span>
            <span className="text-slate-600">|</span>
            <span className="text-rose-400">ERR: {counts.errors}</span>
          </div>

          <div className="flex rounded border border-slate-800 bg-[#080c14] p-0.5 text-[10px] font-semibold">
            {(['ALL', 'WARN+', 'ERROR+'] as const).map((tab) => (
              <button
                key={tab}
                type="button"
                onClick={() => setFilter(tab)}
                className={`rounded px-2 py-0.5 transition ${
                  filter === tab
                    ? 'bg-slate-700 text-white'
                    : 'text-slate-400 hover:text-slate-200'
                }`}
              >
                {tab}
              </button>
            ))}
          </div>
        </div>
      </div>

      <div className="flex-1 divide-y divide-slate-800/40 overflow-y-auto px-3 py-1 font-mono-num text-[11px]">
        {filtered.length === 0 ? (
          <div className="flex h-20 items-center justify-center text-xs text-slate-500">
            No diagnostic events matching filter ({filter}).
          </div>
        ) : (
          filtered.map((log, i) => (
            <div
              key={`${log.ts}-${log.section}-${log.line}-${i}`}
              className={`flex flex-wrap items-baseline gap-2 py-1 ${
                log.level === 'ERROR' || log.level === 'FATAL' ? 'bg-rose-500/5 px-1 rounded' : ''
              }`}
            >
              <span className={`rounded px-1.5 py-0.2 text-[9px] font-bold ${badgeClass(log.level)}`}>
                {log.level}
              </span>
              <span className="rounded bg-slate-800 px-1.5 py-0.2 text-[10px] font-semibold text-slate-300">
                {log.section}
              </span>
              <span className="text-[10px] text-slate-500">
                [{log.file}:{log.line}]
              </span>
              <span className="text-slate-200">{log.msg}</span>
            </div>
          ))
        )}
      </div>
    </section>
  );
};
