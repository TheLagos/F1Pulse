# Local Race recording

The offline telemetry importer supports the 2024 British Grand Prix Race from
TracingInsights/2024 at revision `d1543a71370d9b617b627319f8ad80b2f85dfd5e`.

1. Acquire the pinned source in a scratch directory outside F1Pulse. A sparse
   checkout can select just `British Grand Prix/Race`. Verify that the source
   checkout's HEAD matches the revision above before copying the recording.
2. Copy the Race directory to
   `data/raw/tracinginsights/2024/British Grand Prix/Race/`. Pass that Race
   directory to the importer. Keep the archive's license alongside the copied
   event directory.

The supported layout inside `Race/` is:

```text
session_info.json
drivers.json
session_laptimes.json
<DRIVER>/laptimes.json
<DRIVER>/<LAP>_tel.json
```

The archive identifies TracingInsights-Archive as the copyright holder and
includes an MIT license. Redistribution rights for the underlying F1 data are
unverified. Keep the recording local in the ignored `data/raw/` directory.

[Pinned Race tree](https://github.com/TracingInsights/2024/tree/d1543a71370d9b617b627319f8ad80b2f85dfd5e/British%20Grand%20Prix/Race) ·
[Pinned upstream license](https://github.com/TracingInsights/2024/blob/d1543a71370d9b617b627319f8ad80b2f85dfd5e/LICENSE)
