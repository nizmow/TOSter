## Docs
* When editing the README, avoid details: focus on what the app does, progress, how do develop, etc.
* More detailed docs live in docs/, eg: docs/benchmarks.md records details of what the benchmarks actually do. Don't put that in README.md.

## Tools
* Use mise for dependencies where possible, podman containers next. Try to avoid relying on system tools -- when you have to, ask the operator to make a decision. Ensure any system dependencies are documented in the README.
* Use docs/reference/README.md to access useful reference material when required.

## Implementation
* Leave comments as if someone only vaguely familiar with C and very much new to ST / TOS programming will be reading -- try to make it educational.
