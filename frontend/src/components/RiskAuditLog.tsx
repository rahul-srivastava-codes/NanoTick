import React, { useMemo, useState } from 'react';
import { ShieldAlert, CheckCircle2, AlertTriangle, Download } from 'lucide-react';
import type { AuditEntry, TelemetryFrame } from '../types/telemetry';

interface RiskAuditLogProps {
  frame: TelemetryFrame;
  audits: AuditEntry[];
}

type FilterTab = 'ALL' | 'FILL' | 'REJECT' | 'SEQ_GAP';

export const RiskAuditLog: React.FC<RiskAuditLogProps> = ({ frame, audits }) => {
  const [filter, setFilter] = useState<FilterTab>('ALL');

  const rows = useMemo(() => {
    const source = audits.length > 0 ? audits : frame.audits;
    const sorted = [...source].sort((a, b) => b.ts - a.ts);
    if (filter === 'ALL') return sorted;
    return sorted.filter((r) => r.kind === filter);
  }, [audits, frame.audits, filter]);

  const exportCsv = () => {
    const header = 'timestamp_ns,order_id,kind,side,price,qty,reason\n';
    const body = rows
      .map((r) => `${r.ts},${r.id},${r.kind},${r.side},${r.price.toFixed(2)},${r.qty},${r.reason}`)
      .join('\n');
    const blob = new Blob([header + body], { type: 'text/csv;charset=utf-8;' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `nanotick_audit_${Date.now()}.csv`;
    a.click();
    URL.revokeObjectURL(url);
  };

  return (
    <section className="flex h-full min-h-[260px] flex-col rounded-lg border border-slate-800/80 bg-[#0d131f]">
      {/* Header */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-slate-800/80 px-4 py-2.5">
        <div className="flex items-center gap-2">
          <ShieldAlert className="h-4 w-4 text-rose-400" />
          <h2 className="text-xs font-bold uppercase tracking-wider text-slate-200">
            Pre-Trade Risk &amp; Execution Audit Log
          </h2>
          <span className="font-mono-num text-[10px] text-slate-500">({rows.length})</span>
        </div>

        <div className="flex flex-wrap items-center gap-2.5">
          <div className="hidden items-center gap-2 font-mono-num text-[11px] sm:flex">
            <span className="text-emerald-400">
              OK: {frame.risk.orders_accepted.toLocaleString()}
            </span>
            <span className="text-slate-600">|</span>
            <span className="text-rose-400">
              REJ: {frame.risk.orders_rejected.toLocaleString()}
            </span>
          </div>

          <div className="flex rounded border border-slate-800 bg-[#080c14] p-0.5 text-[10px] font-semibold">
            {(['ALL', 'FILL', 'REJECT', 'SEQ_GAP'] as const).map((tab) => (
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

          <button
            type="button"
            onClick={exportCsv}
            disabled={rows.length === 0}
            className="flex items-center gap-1 rounded border border-slate-700 bg-[#080c14] px-2 py-1 text-[10px] font-semibold text-slate-300 transition hover:border-cyan-500/40 hover:text-cyan-300 disabled:opacity-40"
            title="Export audit log to CSV"
          >
            <Download className="h-3 w-3" />
            CSV
          </button>
        </div>
      </div>

      {/* Table Header */}
      <div className="grid grid-cols-12 border-b border-slate-800/60 bg-[#090e17] px-4 py-1.5 text-[10px] font-semibold uppercase tracking-wider text-slate-500">
        <span className="col-span-2">Type</span>
        <span className="col-span-2">Order / Seq</span>
        <span className="col-span-2">Side</span>
        <span className="col-span-2 text-right">Price</span>
        <span className="col-span-1 text-right">Qty</span>
        <span className="col-span-3 text-right">Status / Reason</span>
      </div>

      {/* Rows */}
      <div className="flex-1 divide-y divide-slate-800/40 overflow-y-auto px-2 py-1 font-mono-num text-xs">
        {rows.length === 0 ? (
          <div className="flex h-36 items-center justify-center text-xs text-slate-500">
            Waiting for market-maker fills, sequence gaps, or pre-trade risk events...
          </div>
        ) : (
          rows.map((row, idx) => {
            const isReject = row.kind === 'REJECT';
            const isGap = row.kind === 'SEQ_GAP';
            return (
              <div
                key={`${row.id}-${row.ts}-${idx}`}
                className={`grid grid-cols-12 items-center rounded px-2 py-1.5 ${
                  isReject
                    ? 'bg-rose-500/5'
                    : isGap
                      ? 'bg-amber-500/5'
                      : 'hover:bg-slate-800/30'
                }`}
              >
                <span className="col-span-2 flex items-center gap-1">
                  {isReject ? (
                    <span className="inline-flex items-center gap-1 rounded bg-rose-500/20 px-1.5 py-0.5 text-[10px] font-bold text-rose-300">
                      REJECT
                    </span>
                  ) : isGap ? (
                    <span className="inline-flex items-center gap-1 rounded bg-amber-500/20 px-1.5 py-0.5 text-[10px] font-bold text-amber-300">
                      <AlertTriangle className="h-2.5 w-2.5" />
                      SEQ_GAP
                    </span>
                  ) : (
                    <span className="inline-flex items-center gap-1 rounded bg-emerald-500/20 px-1.5 py-0.5 text-[10px] font-bold text-emerald-300">
                      <CheckCircle2 className="h-2.5 w-2.5" />
                      FILL
                    </span>
                  )}
                </span>
                <span className="col-span-2 truncate text-slate-400">#{row.id}</span>
                <span
                  className={`col-span-2 font-semibold ${
                    row.side === 'BUY' ? 'text-emerald-400' : 'text-rose-400'
                  }`}
                >
                  {row.side}
                </span>
                <span className="col-span-2 text-right text-slate-200">
                  ${row.price.toFixed(2)}
                </span>
                <span className="col-span-1 text-right text-slate-300">{row.qty}</span>
                <span
                  className={`col-span-3 truncate text-right text-[10px] ${
                    isReject
                      ? 'font-semibold text-rose-300'
                      : isGap
                        ? 'font-semibold text-amber-300'
                        : 'text-slate-500'
                  }`}
                  title={row.reason}
                >
                  {isReject || isGap ? row.reason : 'EXECUTED'}
                </span>
              </div>
            );
          })
        )}
      </div>
    </section>
  );
};
