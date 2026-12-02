# MSVC test portability (2026-12-02)

With the client building under MSVC 19.44 (Visual Studio 2022 17.14, `dev`
preset, Ninja, x64), the full suite first ran on Windows. Three tests failed,
and they fail the same way on unmodified v0.7.0. None was caused by the
Windows retail data.

## `world.destination_private`: CityHub collision triangles

CityHub reported 39,724 primary collision triangles. The test expected 39,745.

`CollisionWorld::build` skips a fan triangle when its cross product
`|n|² < 1e-12`. That product was computed in `float` as `a*b - c*d`. Clang
contracts this to a fused multiply-add on arm64 by default
(`-ffp-contract=on`). MSVC and GCC on x86-64 do not contract it. Instrumenting
the build showed that exactly 21 CityHub triangles change result: without FMA
their cross product rounds to exactly zero, while with FMA a residue of 1e-6 to
1e-4 remains. 39,724 + 21 = 39,745. The older Linux evidence
(`evidence/m2-acceptance/*.xml`) records 39,724, and the expectation of 39,745
matches an arm64 (Apple) run. So the set of collision triangles depended on
the compiler.

Neither count was geometrically right. The area test and the winding test now
compute the cross product of the float edges in `double`. A product of two
floats is exact in `double`, so each component is rounded only once, and
contraction cannot change it. With exact arithmetic, 10 of the 21 slivers are
exactly collinear in float. For those, the FMA residue was only the rounding
error of the second product, so they are now dropped. The other 11 have a real,
tiny area, so they are now kept. CityHub now has **39,735** triangles on every
compiler, and SubwayA still has 14,300. The expectation in `destination_private`
is corrected to 39,735.

The result is stable. CityHub has 9,119 triangles with exactly zero `|n|²`, and
the smallest non-zero `|n|²` is 9.3e-12, ten times the 1e-12 threshold. Only the
`|n|²` sum in double could still be contracted, and that is far below this
margin. On arm64 the count changes from 39,745 to 39,735. No Apple run has
verified this yet.

## `coverage.catalog`: exit 0xc0000409

The source-format guard matched `server_de.h` declarations with
`virtual\s+[^;{}]*?\b(\w+)\s*\((?:[^;{}]|\{\s*\})*?\)\s*=\s*0;`. MSVC's
`std::regex` matcher recurses once per iteration of the alternation group. On
the longest declaration (656 characters to its `;`) it threw
`regex_error(error_stack)`. Nothing caught the exception, so `abort` ran and
MSVC reported a fail-fast (0xc0000409). The test now first replaces each empty
braced default (`{}`) with a brace-free token. The pattern then needs only plain
character-class loops (`\([^;{}]*?\)`), and it finds the same 171 pure virtual
services.

## `train_session.audit`: absent blood sound not counted

`check_effects` used `if constexpr (requires { report.sound_error; })` and similar
checks inside a generic lambda. Under MSVC 19.44, `requires { report.sound_error; }`
evaluated to 1 as an expression, but the `if constexpr` branch on the same
expression did not run. So the absent `gib_impact0.wav` request was never
recorded. Every sound-error check in that lambda was also silently dropped on
MSVC. The negative cases of the audit only pass now that the branch runs. The
lambda now uses named concepts on the report and effect types (`HasSoundError`
and similar). `effect_snapshot.cpp` had the one production use of the same
construct, which sets a model label from `model_path`. It uses a named concept
as well.

## Result

All 1,644 tests pass with MSVC 19.44. Under `ctest -j8`, a few of the
private-data `network.*_processes`/`*_endpoints` tests failed, and the set was
different in each run (for example `admission_processes`, `fire_processes`,
`team_endpoints`, `ctf_endpoints`, `ctf_capture_processes` and
`stream_processes`). These tests start real server and client processes. Every
one of them passes on a serial `ctest --rerun-failed`, so they are sensitive to
machine load. This change did not cause those failures.
The arm64 results (the triangle count, and any movement test that depended on
the 10 dropped slivers) still need an Apple run.
