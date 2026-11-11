# Semtech LR20xx driver (vendored copy)

| | |
|---|---|
| What | Semtech's C driver for the LR2021 / LR20xx radio transceivers |
| Version | Driver v2.1.0 (2026-10-16) |
| From | https://github.com/Lora-net/usp, tag `v1.3.0`, commit `db5bbb0`, folder `smtc_rac_lib/smtc_radio_interface/radio_drivers/lr20xx_driver` |
| Licence | The Clear BSD License, Copyright Semtech Corporation (see `LICENSE.txt`) |
| Copied | `inc/`, `src/`, `LICENSE.txt`, `README.md`, `CHANGELOG.md` |
| Changed | Nothing. `CMakeLists.txt` and this file are ours |

Semtech has no standalone repository for this driver; it lives inside their "Unified Software Platform".

To update: copy the same folder from a newer tag over `inc/` and `src/`, update the table above, rebuild, and rerun the
radio tests. Do not edit the files in `inc/` or `src/`: put fixes in our own radio layer so an update stays a plain copy.

The driver calls six functions we provide (`lr20xx_hal.h`): reset, wake-up, write, read, direct read and direct FIFO
read. Semtech's reference implementation is `examples/radio_hal/lr20xx_hal.c` in the same repository.
