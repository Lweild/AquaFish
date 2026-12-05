# Bench tests

Each file here is a standalone firmware image for one sensor or part, with its own
`[env:test_<x>]` in `platformio.ini`. Flash one, watch its serial output, then flash the
real firmware (`node` / `gateway`) back afterwards.

Replace `COMx` with the board's port (Device Manager → Ports). Leave `--upload-port`
out if only one board is plugged in.

`pio` is not on PATH in PowerShell, so first run:

```powershell
$pio = "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe"
```

## Sensor node board

| Test | Checks | Command |
|---|---|---|
| `test_temp` | DS18B20 on GPIO4 | `& $pio run -e test_temp -t upload -t monitor --upload-port COMx` |
| `test_ph` | pH module on GPIO32 | `& $pio run -e test_ph -t upload -t monitor --upload-port COMx` |
| `test_tds` | TDS meter on GPIO33 | `& $pio run -e test_tds -t upload -t monitor --upload-port COMx` |

## Gateway board

| Test | Checks | Command |
|---|---|---|
| `test_turbidity` | turbidity on GPIO34 | `& $pio run -e test_turbidity -t upload -t monitor --upload-port COMx` |
| `test_water` | water level strip on GPIO33 (power GPIO27) | `& $pio run -e test_water -t upload -t monitor --upload-port COMx` |
| `test_servo` | feeder servo on GPIO18 (type `0`–`180`, `sweep`, `off`) | `& $pio run -e test_servo -t upload -t monitor --upload-port COMx` |

## Either board

| Test | Checks | Command |
|---|---|---|
| `test_wifi` | WiFi connection with `secrets.h` | `& $pio run -e test_wifi -t upload -t monitor --upload-port COMx` |

## Back to the real firmware

```powershell
& $pio run -e node -t upload --upload-port COMx
```

```powershell
& $pio run -e gateway -t upload -t monitor --upload-port COMy
```

Serial monitor only (no upload): `& $pio device monitor -b 115200`. Exit it with `Ctrl+C`.

## Adding a test

Create `src/tests/test_<x>.cpp`, add an env to `platformio.ini`, and add a row here:

```ini
[env:test_<x>]
build_src_filter = -<*> +<tests/test_<x>.cpp>
```
