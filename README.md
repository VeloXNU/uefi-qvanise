# uefi-qvanise

Mu / EDK2 UEFI platform integration and brick-safe Guard Watchdog (`WDT_BARK_MS=30000`, `WDT_BITE_MS=45000`) for **nubia Pad Pro (`NT01` / `qvanise`, SM8650)**.

## Key Components

- `mu/qvanisePkg/`: Board DXE, `QcomMemorySetupDxe` (>4 GiB memory discovery), `Nt01BootArgsToml.h` (reads `\EFI\UniXNU\unixnu.toml`), `Nt01BootMemoryDxe`, and `Nt01ProbeBds`
- `Nt01MuGuard.{c,h}` & `Nt01VirtWdt.{c,h}`: Mandatory 30s bark / 45s bite Guard Watchdog + 2 MiB `RAMCON` capture ring
- `Nt01FontAa3.h`: Open anti-aliased ASCII bitmap font table (30x54) for boot console diagnostics
- `build-firmware.sh`, `verify-fv.py`, `verify-guard-split.py`: Isolated UEFI build and Guard verification scripts

## Safety Policy

- Always maintain `WDT_BARK_MS=30000` and `WDT_BITE_MS=45000`.
- Boot via `fastboot boot` only (`fastboot flash` / `erase` forbidden).

## License

`BSD-2-Clause-Patent` — see [LICENSE](LICENSE).
