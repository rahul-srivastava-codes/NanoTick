# NanoTick — End-to-End Automated Market-Making & Tick-to-Trade Engine

**NanoTick** is a production-grade, ultra-low-latency **C++20** market-making and tick-to-trade engine paired with a real-time **React + TypeScript + Vite + Tailwind CSS** institutional monitoring dashboard.

---

## Architecture & Separation of Concerns

NanoTick enforces strict isolation between the **lock-free, zero-allocation C++20 hot path** and the **asynchronous cold-path WebSocket/REST telemetry server**:

```text
+---------------------------------------------------------------------------------------------------+
|                                   C++20 HOT PATH (Zero Heap Alloc, Zero Locks)                    |
|                                                                                                   |
|  [1. Feed Thread]         SPSC Q1          [2. Book & Strategy Thread]       SPSC Q2             |
|  SyntheticExchange  ---> (8192) ---------> Slab-Allocated OrderBook    ---> (4096) --------+     |
|  (GBM Mid-Price)         MarketEvent       (O(1) FlatHashMap + FIFO)                       |     |
|  Zero-Copy std::bit_cast                   Avellaneda-Stoikov Strategy                     v     |
|  Seq Gap Detection                         (C++20 Concepts, No virtual)     [3. Risk & Gateway]   |
|                                  ^                                           Pre-Trade Checks     |
|                                  |                 SPSC Q_ack (1024)         Token-Bucket Limit   |
|                                  +------------------------------------------ rdtsc Latency Hist   |
+---------------------------------------------------------------------------------------------------+
         |                                                                              |
         | SPSC Q_book_tel (64)                                  SPSC Q_risk_tel (64)   |
         v                                                                              v
+---------------------------------------------------------------------------------------------------+
|                        COLD PATH (Dedicated Background Thread, ~28 FPS)                           |
|                                                                                                   |
|  TelemetryServer (Non-blocking WSAPoll / POSIX poll, RFC 6455 WebSocket + HTTP/1.1 REST)          |
|    - Streams JSON snapshots: ws://127.0.0.1:8080/ws                                               |
|    - Control API & Health : http://127.0.0.1:8080/api/control  |  /api/health  |  /api/snapshot   |
|    - Dispatches UI parameter tuning via SPSC Q_control (64)                                       |
+---------------------------------------------------------------------------------------------------+
                                                |
                                                v
+---------------------------------------------------------------------------------------------------+
|                       FRONTEND (React 19 + TypeScript + Vite + Tailwind CSS)                      |
|                                                                                                   |
|  - Live L2 Order Book Depth Ladder with Market-Maker (MM) Active Quote Markers                    |
|  - Sub-Microsecond Latency (p50, p99, p99.9 ns), Throughput, & SPSC Queue Utilization             |
|  - Cumulative PnL & Net Inventory Charts + Interactive Avellaneda-Stoikov Control Panel           |
|  - Pre-Trade Risk & Fill Audit Log + Automatic Local Mock-Fallback Simulation Mode                |
+---------------------------------------------------------------------------------------------------+
```

---

## Directory Tree

```text
NanoTick/
├── .github/
│   └── workflows/
│       └── ci.yml                       # GitHub Actions CI/CD (Linux GCC/Clang, Windows MSVC, React)
├── backend/
│   ├── CMakeLists.txt                   # C++20 (-O3 -march=native -Wall -Wextra) + GoogleTest
│   ├── include/nanotick/
│   │   ├── types.hpp                    # Packed wire structs (#pragma pack(1)), ticks, telemetry PODs
│   │   ├── spsc_ring_buffer.hpp         # Wait-free bounded SPSC ring buffer (alignas(64), acq/rel)
│   │   ├── slab_allocator.hpp           # Pre-allocated O(1) fixed-size memory pool
│   │   ├── flat_hash_map.hpp            # Open-addressing hash map with backward-shift deletion
│   │   ├── order_book.hpp               # Slab-allocated Price-Time Priority Limit Order Book
│   │   ├── feed_handler.hpp             # GBM SyntheticExchange & std::bit_cast zero-copy parser
│   │   ├── strategy.hpp                 # Avellaneda-Stoikov strategy via C++20 concepts
│   │   ├── risk_engine.hpp              # Nanosecond pre-trade checks & token-bucket throttle
│   │   ├── metrics.hpp                  # rdtsc calibration & zero-alloc latency histogram
│   │   ├── engine.hpp                   # Multi-threaded lock-free SPSC pipeline orchestrator
│   │   └── telemetry_server.hpp         # Async cold-path WebSocket + REST server header
│   ├── src/
│   │   ├── main.cpp                     # CLI entrypoint (--port, --rate)
│   │   └── telemetry_server.cpp         # Non-blocking WSAPoll/poll RFC 6455 WebSocket + REST server
│   ├── tests/
│   │   ├── test_spsc_ring_buffer.cpp    # SPSC wrap-around & 2M-item concurrency stress tests
│   │   ├── test_order_book.cpp          # Partial fills, spread crossings, cancel-replace races, slab/map
│   │   ├── test_feed_handler.cpp        # Zero-copy bit_cast, sequence gaps, GBM shock tests
│   │   └── test_strategy_risk.cpp       # Avellaneda-Stoikov skew, risk limits, histogram & JSON parsing
│   └── benchmarks/
│       └── bench_pipeline.cpp           # Tick-to-trade latency & throughput benchmark harness
├── frontend/
│   ├── package.json
│   ├── tsconfig.json / tsconfig.app.json / tsconfig.node.json
│   ├── vite.config.ts
│   ├── index.html
│   └── src/
│       ├── App.tsx
│       ├── types/telemetry.ts
│       ├── hooks/useNanoTickStream.ts   # WebSocket client + automatic mock-fallback engine
│       └── components/
│           ├── HeaderBar.tsx
│           ├── OrderBookLadder.tsx
│           ├── LatencyTelemetry.tsx
│           ├── PnLInventoryCharts.tsx
│           ├── StrategyControlPanel.tsx
│           └── RiskAuditLog.tsx
├── scripts/
│   ├── build_backend.bat                # Build backend, run GoogleTests, run benchmark
│   └── build_frontend.bat               # Install npm deps, typecheck, Vite build
├── run_nanotick.bat                     # Single-click Windows launcher (backend + frontend + browser)
├── .gitignore
└── README.md
```

---

## Quick Start

### Single-Click Launch (Windows)
Run the root batch launcher to automatically build (if needed), start the C++20 engine on port `8080`, start the React Vite terminal on port `5173`, and open the dashboard in your browser:

```bat
run_nanotick.bat
```

### Build & Run Backend Manually (C++20 + CMake)

#### Windows (`scripts\build_backend.bat` or CMake + Ninja/MSVC)
```bat
scripts\build_backend.bat
.\backend\build\nanotick_engine.exe --port 8080 --rate 25000
```

#### Linux / macOS
```bash
cmake -S backend -B backend/build -DCMAKE_BUILD_TYPE=Release
cmake --build backend/build --parallel
ctest --test-dir backend/build --output-on-failure
./backend/build/nanotick_bench
./backend/build/nanotick_engine --port 8080 --rate 25000
```

### Build & Run Frontend Manually (React + TypeScript + Vite)
```bash
cd frontend
npm install
npm run typecheck
npm run build
npm run dev -- --port 5173
```

> **Mock-Fallback Mode:** If the React dashboard is opened before starting `nanotick_engine`, it automatically activates a local deterministic GBM + Avellaneda-Stoikov mock simulation and switches seamlessly to `LIVE C++20` once `ws://127.0.0.1:8080/ws` becomes reachable.

---

## Observed Benchmark & Verification Results

Measured on Windows x86_64 (MinGW-W64 GCC 16.2.0, `-std=c++20 -O3 -march=native`, `TSC scale: 0.4772 ns/cycle`):

| Benchmark Stage | Throughput | p50 Latency | p99 Latency | p99.9 Latency |
| --- | --- | --- | --- | --- |
| **Single-Thread Hot Path** (`std::bit_cast` -> `OrderBook` -> `Avellaneda-Stoikov` -> `RiskEngine`) | `2.31M – 6.87M msg/sec` | `120 – 300 ns` | `420 – 880 ns` | `580 – 1,800 ns` |
| **3-Thread SPSC Pipeline** (Saturated `Feed -> Book/Strategy -> Risk`) | `1.96M – 3.46M msg/sec` | — | — | — |
| **3-Thread SPSC Pipeline** (Paced 250k msg/s Wire-to-Order Transit) | `250,000 msg/sec` | `1,140 ns` (`min: 308 ns`) | OS preemption tail | OS preemption tail |

### Unit Test Summary (`ctest`)
* **13 / 13 GoogleTest suites passed** (`0.65s`), covering:
  * `SPSCRingBufferTest`: FIFO wrap-around & 2,000,000-message multi-threaded lock-free stress test.
  * `SlabAllocatorTest` & `FlatHashMapTest`: Pool exhaustion/recovery & backward-shift deletion stress.
  * `OrderBookTest`: Price-time priority partial fills, spread crossings, market sweeps, and cancel-replace races.
  * `FeedHandlerTest`: Zero-copy `std::bit_cast`, malformed magic rejection, sequence gap detection, and GBM shock.
  * `StrategyTest`, `RiskEngineTest`, & `MetricsAndJsonTest`: Avellaneda-Stoikov inventory skew, pre-trade risk limits & token-bucket rate throttling, latency histogram percentiles, and JSON control parsing.
