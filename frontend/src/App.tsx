import React from 'react';
import { HeaderBar } from './components/HeaderBar';
import { LatencyTelemetry } from './components/LatencyTelemetry';
import { OrderBookLadder } from './components/OrderBookLadder';
import { PnLInventoryCharts } from './components/PnLInventoryCharts';
import { RiskAuditLog } from './components/RiskAuditLog';
import { StrategyControlPanel } from './components/StrategyControlPanel';
import { SystemDiagnosticsLog } from './components/SystemDiagnosticsLog';
import { useNanoTickStream } from './hooks/useNanoTickStream';

export const App: React.FC = () => {
  const { mode, frame, history, params, sessionAudits, systemLogs, sendControl } =
    useNanoTickStream();

  return (
    <div className="flex min-h-screen flex-col bg-[#070b12] text-slate-100">
      <HeaderBar mode={mode} frame={frame} params={params} onControl={sendControl} />

      <main className="mx-auto grid w-full max-w-[1680px] flex-1 grid-cols-1 gap-3.5 p-4 lg:grid-cols-12">
        {/* Left Column: L2 Order Book Ladder */}
        <div className="lg:col-span-4">
          <OrderBookLadder frame={frame} />
        </div>

        {/* Center/Right Columns: Telemetry, PnL/Inventory, Controls, Audit Log, System Diagnostics */}
        <div className="flex flex-col gap-3.5 lg:col-span-8">
          <LatencyTelemetry frame={frame} history={history} />

          <div className="grid grid-cols-1 gap-3.5 xl:grid-cols-2">
            <PnLInventoryCharts frame={frame} history={history} params={params} />
            <StrategyControlPanel params={params} onControl={sendControl} />
          </div>

          <RiskAuditLog frame={frame} audits={sessionAudits} />

          <SystemDiagnosticsLog logs={systemLogs} />
        </div>
      </main>
    </div>
  );
};

export default App;
