# Ballercade

Ballercade is a portable-C emulator project for the Bally Astrocade home console.

- Keep one deterministic machine behind a small native C interface. Put file IO,
  platform policy, and libretro/libfuturo translation at the edges. Use domain
  names and introduce a boundary when it gives a device, host, or test clear
  ownership.
- Prioritize a qualified libfuturo route from the first usable machine slice.
  Keep libretro as the first owner-play route on RetroArch and ES-DE. Record
  exact artifacts and evidence for each host.
- Prefer a small release-ready vertical slice and early user feedback. Cover
  success, failure and boundary behavior. Use deterministic properties,
  meaningful mutation checks and independent references where they reveal bugs.
  Minimize discoveries into ordinary regression tests.
- For consequential decisions, compare the relevant stakeholder perspectives
  and use independent subagent reviews when authorized. Prefer primary sources,
  challenge the highest-risk assumptions, and converge on one recommendation
  per decision. Stop expanding the review when it stops changing the outcome.
  Prefer a little local duplication over a dependency that adds more upkeep
  than it removes. Run cheap consistency checks before expensive suites.
- Keep owner data, firmware, game files and raw playtest logs in `.local/` or
  outside the checkout. Commit only deliberately publishable, rights-cleared
  materials. Read [maintainer workflow](docs/maintainer-workflow.md) before
  committing or packaging. Never include private source locations in public files.
- For each CI/CD run or rerun, inspect queue delays, job and step timings, and
  failure logs during the run and at completion. Shorten time to actionable
  feedback where measurements support it. Before narrowing a check, account
  for its unique coverage and diagnostics. Look for low-value or duplicate
  checks and for ways to surface failures earlier. Record improvements that
  need separate scope.
- Every change lands on `main` through a pull request whose two required checks
  run, so there is no direct push to `main`. Never put `[skip ci]` on a pull
  request: its required checks would stay pending. Do not spend CI runs on
  guidance-only Markdown such as this file either: run
  `tools/check-public-tree.sh --history HEAD` locally as the pre-push check and
  batch the Markdown into a pull request that needs CI. Files under `docs/` ship in the package and still need CI.
- Keep lessons from a session durable: fix them at once, or record them as
  OpenGSD todos or seeds in `.planning`.
- Maintainers with planning access should read `.planning/bootstrap/START-HERE.md`
  before OpenGSD kickoff and keep `.planning` in its own ignored Git checkout.
  Public contributors and CI can work from the public tree alone.
- At each milestone boundary, automatically refresh the existing
  `.planning/ROLLING-ROADMAP.md` from new evidence and scope the next milestone
  using the kickoff workflow in `.planning/bootstrap/START-HERE.md`.
