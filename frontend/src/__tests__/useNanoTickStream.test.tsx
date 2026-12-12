import { act, renderHook } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { useNanoTickStream } from '../hooks/useNanoTickStream';

class MockWebSocket {
  static instances: MockWebSocket[] = [];
  static OPEN = 1;
  static CLOSED = 3;

  url: string;
  readyState = 0;
  sent: string[] = [];
  onopen: (() => void) | null = null;
  onmessage: ((ev: { data: string }) => void) | null = null;
  onerror: (() => void) | null = null;
  onclose: (() => void) | null = null;

  constructor(url: string) {
    this.url = url;
    MockWebSocket.instances.push(this);
  }

  send(data: string) {
    this.sent.push(data);
  }

  close() {
    this.readyState = MockWebSocket.CLOSED;
    this.onclose?.();
  }

  triggerOpen() {
    this.readyState = MockWebSocket.OPEN;
    this.onopen?.();
  }

  triggerMessage(data: string) {
    this.onmessage?.({ data });
  }
}

describe('useNanoTickStream Hook Integration', () => {
  beforeEach(() => {
    MockWebSocket.instances = [];
    vi.useFakeTimers();
    vi.stubGlobal('WebSocket', MockWebSocket as unknown as typeof WebSocket);
    vi.stubGlobal('fetch', vi.fn(() => Promise.resolve({ ok: true } as Response)));
  });

  afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
  });

  it('connects to live WebSocket, decodes telemetry, logs malformed JSON, and dispatches controls', () => {
    const { result } = renderHook(() => useNanoTickStream());
    expect(result.current.mode).toBe('CONNECTING');
    expect(MockWebSocket.instances.length).toBe(1);

    const ws = MockWebSocket.instances[0];
    act(() => {
      ws.triggerOpen();
    });
    expect(result.current.mode).toBe('LIVE');

    // Valid live frame
    act(() => {
      ws.triggerMessage(
        JSON.stringify({
          ...result.current.frame,
          messages_processed: 9999,
          mid_price: 101.25,
          audits: [{ ts: 500, id: 77, kind: 'FILL', side: 'BUY', price: 101.23, qty: 10, reason: 'NONE' }],
          logs: [{ ts: 501, level: 'INFO', section: 'ENGINE', file: 'engine.hpp', line: 77, msg: 'Live OK' }],
        })
      );
    });

    expect(result.current.frame.messages_processed).toBe(9999);
    expect(result.current.frame.mid_price).toBe(101.25);
    expect(result.current.sessionAudits).toHaveLength(1);
    expect(result.current.systemLogs.some((l) => l.msg === 'Live OK')).toBe(true);

    // Malformed payload gets caught and logged to systemLogs
    act(() => {
      ws.triggerMessage('{not-valid-json');
    });
    expect(result.current.systemLogs.some((l) => l.section === 'JSON_DECODE' && l.level === 'ERROR')).toBe(true);

    // Control dispatch goes over open WebSocket
    act(() => {
      result.current.sendControl({ gamma: 0.25, volatility_shock: true });
    });
    expect(ws.sent).toContain(JSON.stringify({ gamma: 0.25, volatility_shock: true }));
  });

  it('falls back to mock mode when WebSocket fails to connect and supports mock seq-gap/reset', () => {
    const { result } = renderHook(() => useNanoTickStream());

    act(() => {
      vi.advanceTimersByTime(700);
    });
    expect(result.current.mode).toBe('MOCK');

    act(() => {
      vi.advanceTimersByTime(300);
    });
    expect(result.current.frame.bids.length).toBeGreaterThan(0);

    act(() => {
      result.current.sendControl({ inject_seq_gap: true });
    });
    expect(result.current.sessionAudits.some((a) => a.kind === 'SEQ_GAP')).toBe(true);

    act(() => {
      result.current.sendControl({ reset_stats: true });
    });
    expect(result.current.sessionAudits).toHaveLength(0);
  });
});
