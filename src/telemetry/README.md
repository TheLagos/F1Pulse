# Offline Race telemetry

Link `f1::telemetry` and include `telemetry/Telemetry.hpp`. Pass the explicit
local Race directory described in [the data guide](../../data/README.md). Keep
that directory stable during a loader call. Source identity includes the
declared archive revision and the paths used for each lap.

```cpp
#include "telemetry/Telemetry.hpp"

namespace telemetry = f1_pulse::telemetry;

auto demo(const std::filesystem::path& race_root) -> telemetry::Result<telemetry::LapComparison>
{
    const auto session = telemetry::load_session(race_root);
    if (!session)
    {
        return std::unexpected(session.error());
    }

    const auto summarize = [&](std::string_view driver) -> telemetry::Result<telemetry::LapMetrics> {
        const auto lap = telemetry::load_lap(*session, driver, 3);
        if (!lap)
        {
            return std::unexpected(lap.error());
        }
        const auto trace = telemetry::load_trace(*session, driver, 3);
        if (!trace)
        {
            return std::unexpected(trace.error());
        }
        return telemetry::analyze_lap(&*lap, &*trace);
    };

    const auto ham = summarize("HAM");
    if (!ham)
    {
        return std::unexpected(ham.error());
    }
    const auto ver = summarize("VER");
    if (!ver)
    {
        return std::unexpected(ver.error());
    }
    return telemetry::compare_laps(*ham, *ver);
}
```

Call `analyze_lap` with a null trace or null lap pointer when only one source
is available. Timing deltas require complete, clean timing on both laps.
Telemetry deltas use the availability of each individual metric. A negative
timing delta means A recorded a shorter time.

Peak speed is the maximum among recorded samples. Throttle and brake share
are time-weighted estimates over observed intervals of at most 0.5 seconds.
Each interval uses the value at its first sample. Use coverage to show how
much observed time contributed, especially when sampling is uneven or gaps
were excluded. Report throttle differences in percentage points and multiply
brake fractions by 100 for percentages. The binary brake state supports
occupancy estimates only. Avoid inferring brake pressure, exact track-position
correspondence, or the cause of a sector-time difference from these results.

Track position (`x`, `y` in each trace) and rainfall (`wR` in the shared
timing table) are auxiliary. An absent column or an explicitly missing cell
(`null`, `"None"`) leaves the value unknown without a diagnostic. A column that
is present but not a matching array, or a cell that is not a usable value,
also leaves it unknown and adds one `MalformedValue` warning per field: on the
trace for `x`/`y`, and on the selected lap for `wR`. `Session::recorded_timing` and
`lap_events` read the shared table only, so they never open a driver file. A
broken `<DRIVER>/laptimes.json` fails `load_lap` for that driver alone; the
session and the other drivers still load. `sector_boundaries` places S1 and
S1+S2 on a trace by elapsed time, and `sample_gaps` lists the distance spans
between kept samples that are at least 50 m apart.
`track_outline` turns a reference lap into at most 400 positioned points
ordered by distance, and `point_at` interpolates a position on that outline.

## Optional local smoke test

Set `F1_TELEMETRY_RACE_ROOT` to the Race directory, then run the built
`f1_telemetry_tests` executable with `--test-suite=local_smoke --no-skip=true`.
The regular CTest suites use synthetic fixtures.
