import { spawn } from 'node:child_process';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const rootDir = path.resolve(__dirname, '..');

const PORT = 19105;
const LOG_FILE = path.join(rootDir, 'logs', 'e2e_engine.log');

function findEngineBinary() {
  const candidates = [
    path.join(rootDir, 'backend', 'build', 'nanotick_engine.exe'),
    path.join(rootDir, 'backend', 'build', 'Release', 'nanotick_engine.exe'),
    path.join(rootDir, 'backend', 'build', 'nanotick_engine'),
  ];
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  throw new Error(`nanotick_engine binary not found. Checked: ${candidates.join(', ')}`);
}

async function waitForHealth(url, timeoutMs = 5000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    try {
      const res = await fetch(url);
      if (res.ok) {
        return await res.json();
      }
    } catch {
      // retry
    }
    await new Promise((r) => setTimeout(r, 100));
  }
  throw new Error(`Timed out waiting for ${url}`);
}

async function main() {
  const engineBin = findEngineBinary();
  fs.mkdirSync(path.dirname(LOG_FILE), { recursive: true });
  if (fs.existsSync(LOG_FILE)) fs.unlinkSync(LOG_FILE);

  console.log(`[E2E] Launching ${engineBin} on port ${PORT}...`);
  const proc = spawn(engineBin, ['--port', String(PORT), '--rate', '25000', '--log-file', LOG_FILE], {
    stdio: ['ignore', 'pipe', 'pipe'],
  });

  let stdoutBuf = '';
  let stderrBuf = '';
  proc.stdout.on('data', (d) => { stdoutBuf += d.toString(); });
  proc.stderr.on('data', (d) => { stderrBuf += d.toString(); });

  try {
    // 1. Health Endpoint
    const health = await waitForHealth(`http://127.0.0.1:${PORT}/api/health`);
    assert.equal(health.status, 'ok');
    assert.equal(health.engine, 'nanotick');
    console.log('[E2E] PASS: GET /api/health');

    // 2. WebSocket Live Stream + Bidirectional Control
    const frames = [];
    const ws = new WebSocket(`ws://127.0.0.1:${PORT}/ws`);

    await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error('WebSocket open timeout')), 5000);
      ws.addEventListener('open', () => {
        clearTimeout(timer);
        resolve();
      });
      ws.addEventListener('error', (err) => {
        clearTimeout(timer);
        reject(err);
      });
    });

    ws.addEventListener('message', (ev) => {
      frames.push(JSON.parse(String(ev.data)));
    });

    // Wait for initial frames
    await new Promise((r) => setTimeout(r, 400));
    assert.ok(frames.length >= 2, `Expected >= 2 WS frames, got ${frames.length}`);
    const first = frames[frames.length - 1];
    assert.ok(first.bids.length > 0 && first.asks.length > 0, 'Expected non-empty L2 depth');
    assert.ok(first.best_bid < first.best_ask, 'Expected uncrossed BBO');
    console.log(`[E2E] PASS: WebSocket streaming active (${frames.length} initial frames, mid=$${first.mid_price})`);

    // Send live strategy + risk + fault-injection mutations over WS
    ws.send(
      JSON.stringify({
        gamma: 0.19,
        kappa: 2.7,
        volatility_shock: true,
        inject_seq_gap: true,
        quote_size: 35,
        max_order_size: 12,
      })
    );

    const waitUntil = async (predicate, desc, timeoutMs = 3000) => {
      const end = Date.now() + timeoutMs;
      while (Date.now() < end) {
        const latest = frames[frames.length - 1];
        if (latest && predicate(latest)) return latest;
        await new Promise((r) => setTimeout(r, 50));
      }
      throw new Error(`Timed out waiting for: ${desc}`);
    };

    const mutated = await waitUntil(
      (f) =>
        Math.abs(f.params.gamma - 0.19) < 1e-4 &&
        Math.abs(f.params.kappa - 2.7) < 1e-4 &&
        f.params.volatility_shock === true &&
        f.seq_gaps >= 1 &&
        f.risk.orders_rejected > 0,
      'mutated params, seq_gaps >= 1, and orders_rejected > 0'
    );
    console.log(
      `[E2E] PASS: Bidirectional WS controls verified (seq_gaps=${mutated.seq_gaps}, rejected=${mutated.risk.orders_rejected})`
    );

    // Verify reset_stats
    ws.send(JSON.stringify({ quote_size: 15, max_order_size: 50, reset_stats: true }));
    const afterReset = await waitUntil(
      (f) => f.seq_gaps === 0 && f.inventory === 0 && f.params.max_order_size === 50,
      'reset_stats clearing seq_gaps and inventory'
    );
    assert.equal(afterReset.seq_gaps, 0);
    console.log('[E2E] PASS: reset_stats verified');

    ws.close();

    // 3. Verify GET /api/logs & GET /api/snapshot
    const logsRes = await fetch(`http://127.0.0.1:${PORT}/api/logs`);
    assert.equal(logsRes.status, 200);
    const logsJson = await logsRes.json();
    assert.ok(Array.isArray(logsJson.logs) && logsJson.logs.length > 0, 'Expected non-empty /api/logs');
    assert.ok(
      logsJson.logs.some((l) => l.section === 'FEED_HANDLER'),
      'Expected FEED_HANDLER sequence gap log'
    );
    console.log(`[E2E] PASS: GET /api/logs verified (${logsJson.logs.length} entries, warns=${logsJson.warnings})`);

    // 4. Verify React production dist artifacts exist
    const distIndex = path.join(rootDir, 'frontend', 'dist', 'index.html');
    assert.ok(fs.existsSync(distIndex), 'Expected frontend/dist/index.html to be built');
    console.log('[E2E] PASS: React production dist verified');
  } finally {
    proc.kill('SIGTERM');
    await new Promise((r) => setTimeout(r, 300));
    if (!proc.killed) proc.kill('SIGKILL');
  }

  // 5. Verify persistent engine log file on disk
  assert.ok(fs.existsSync(LOG_FILE), 'Expected persistent engine log file to exist');
  const logText = fs.readFileSync(LOG_FILE, 'utf8');
  assert.ok(logText.includes('TELEMETRY_NET'), 'Expected TELEMETRY_NET entry in log file');
  assert.ok(logText.includes('FEED_HANDLER'), 'Expected FEED_HANDLER entry in log file');
  fs.unlinkSync(LOG_FILE);

  if (stderrBuf.includes('[FATAL]')) {
    throw new Error(`Unexpected FATAL in stderr:\n${stderrBuf}\nstdout:\n${stdoutBuf}`);
  }
  console.log('[E2E] ALL FULL-STACK E2E CHECKS PASSED!');
}

main().catch((err) => {
  console.error('[E2E] FAILED:', err);
  process.exit(1);
});
