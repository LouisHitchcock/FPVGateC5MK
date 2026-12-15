# Proposed GitHub triage labels

Apply a type and one technical area when they help someone find or review the issue. Add opportunity or hardware labels when there is a concrete task or validation need. Use an issue’s text to capture dependencies and complexity until a difficulty label helps contributors choose. Existing live labels can remain in use during the transition.

| Label | Colour | Use |
| --- | --- | --- |
| `good first issue` | `7057ff` | Small, explained task with a clear way to check it |
| `help wanted` | `008672` | Scoped work open to external contributors |
| `bug` | `d73a4a` | Behaviour differs from the expected result |
| `enhancement` | `a2eeef` | Improvement to an existing or new capability |
| `documentation` | `0075ca` | Guides, examples or contributor instructions |
| `regression` | `b60205` | Previously working behaviour changed |
| `testing` | `bfd4f2` | Coverage, fixtures or validation tooling |
| `status: needs discussion` | `fef2c0` | Design or scope needs agreement |
| `status: needs testing` | `fbca04` | A specific validation step is outstanding |
| `hardware required` | `f9d0c4` | Physical equipment is required to finish validation |
| `no hardware required` | `c2e0c6` | The issue can be completed and checked locally |
| `area: rf and sampling` | `1d76db` | Tuning, capture, measurement or scan cadence |
| `area: host link` | `1d76db` | Host UART, records, clocks or firmware update |
| `area: usb and rotorhazard` | `1d76db` | Receiver USB modes and direct RotorHazard support |
| `web-ui` | `1d76db` | C5MK browser tools and browser-side transport |
| `ci` | `ededed` | Builds, checks or packaging workflows |

For first issues, include the relevant paths, acceptance criteria and a test command or manual check. Mention a maintainer-assisted hardware step explicitly if equipment is scarce. Reserve status labels for what needs attention now. Revisit the taxonomy if contributors regularly need to filter by difficulty, mentorship or performance.

This is a proposed catalogue for maintainer review.
