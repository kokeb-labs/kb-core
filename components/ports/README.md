# components/ports/

MCU family ports live in their own repositories, `port-<family>` (brandless, ADR-0008), each **its own CMake project**
that uses kb-core only through its installed package or ESP-IDF component (ADR-0007). kb-core's own build never adds
an MCU port, and no new MCU port starts here (owner decision, 2026-12-05).

| Folder | Project | Repository | Status |
| --- | --- | --- | --- |
| [`esp32/`](esp32/README.md) | `kb_port_esp32` | `port-esp32` | an unbuilt skeleton, not the port: the port is the repository `port-esp32`; this folder is removed by the move change |
| - | - | `port-stm32` | its own repository from the start |
| [`host/`](host/README.md) | `kb_rtos_backend_host` | stays in kb-core | the std::thread RTOS backend for PC tests, built in kb-core's own project |

`host/` is the one port that kb-core's own build adds (it has no SDK and never leaves the PC); the MCU ports are
never added from here. Its other half, the platform-free bus and pin test doubles, is `components/lib/interfaces/host/`.
