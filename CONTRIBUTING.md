# Contributing to C5MK

We welcome pull requests from first-time and experienced contributors. You can help with documentation, browser behaviour, portable tests or firmware. Pick a [good first issue](https://github.com/LouisHitchcock/FPVGateC5MK/issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22), a [help wanted issue](https://github.com/LouisHitchcock/FPVGateC5MK/issues?q=is%3Aissue+is%3Aopen+label%3A%22help+wanted%22), or a small problem you can reproduce. Comment on an issue you’re taking so others can coordinate.

C5MK owns ESP32-C5 scanning, host-link framing, direct RotorHazard USB and the C5MK browser tools. Report FPVGate race control, embedded UI, storage and S3 host-side issues in [FPVGate](https://github.com/LouisHitchcock/FPVGate/issues). For a link issue that crosses both, open one report with both firmware versions, the transport and where the symptoms first appear. Link any follow-up issue.

## Which changes can go straight to a PR?

Send focused bug fixes, documentation, small UI fixes, tests, minor performance changes and backwards-compatible improvements directly. Open an issue before substantial new features, architecture or timing algorithm changes, breaking APIs, protocol changes, new hardware targets, large dependencies or broad refactors. Early draft PRs are welcome when you want feedback on an approach or need help with validation.

## Set up a working copy

Fork the repository on GitHub. Replace `YOUR-GITHUB-NAME` with your account.

```sh
git clone https://github.com/YOUR-GITHUB-NAME/FPVGateC5MK.git
cd FPVGateC5MK
git remote add upstream https://github.com/LouisHitchcock/FPVGateC5MK.git
git fetch upstream
git switch -c fix/short-description upstream/main
```

Use a short branch name that describes the work. Prefixes such as `docs/` and `fix/` are useful. Keep commits focused and use subjects that describe the change.

Start with [Development](docs/DEVELOPMENT.md) for installation, board selection, flashing and serial diagnostics. PlatformIO installs the pinned framework and toolchain. From the root:

```sh
python -m pip install platformio==6.1.18
cd multipilot
python -m platformio run -e c5zero
```

Select `c5mkaio` or `xiaoc5` if appropriate for your receiver and wiring. See [architecture](docs/ARCHITECTURE.md) for the scan task and link, and [testing](docs/TESTING.md) for host and bench workflows. Firmware is in `multipilot/src/`, the browser tools are in `multipilot/web/`, and the portable UART host reference is in `host/c5host/`.

## Code style, comments and documentation

- **Match nearby style:** Follow the conventions of the file you are editing and respect `.editorconfig`. Do not reformat untouched lines in a functional pull request.
- **Comments explain why, not what:** Add concise comments to explain why non-obvious code exists (RF/radio quirks, scan-cadence or SRAM/IRAM constraints, UART/USB ownership, clock rollover or wire compatibility). Avoid narrating obvious code or leaving commented-out dead code.
- **Plain, clean prose:** Do not use emojis or em dashes in code, comments or documentation. Use British English in newly written documentation.
- **Keep docs in sync:** Update the relevant guide and fixtures in the same pull request when changing behaviour, link protocol, USB modes, build targets or browser tools. Link to existing guides rather than duplicating command lists.

## Validate and submit

1. Follow the style of nearby source and keep the change scoped. Update the current guide or contract if behaviour changes. For a protocol change, include byte-level fixtures and consider existing host and receiver versions.
2. Run the relevant [hardware-free checks](docs/DEVELOPMENT.md#testing). Documentation, UI logic and portable code can all be reviewed without a board. For UI changes, include screenshots or describe keyboard/mobile checks as applicable.
3. For hardware testing, record board, receiver, firmware version or commit, and expected versus observed results. **Need a bench test?** Say so in the PR and describe one reproducible case, the equipment needed and what would count as a pass.
4. Push your branch to your fork and open a PR against GitHub `main` unless a maintainer names a different base. Link the issue, describe the change and list checks run and outstanding. Select **Create draft pull request** if it still needs feedback or testing.
5. Respond to review on the relevant thread. Push follow-up commits to the same branch, mention what changed and mark a draft ready when it’s ready for review.

[Report a bug or propose an enhancement](https://github.com/LouisHitchcock/FPVGateC5MK/issues/new/choose) with a short reproduction or use case. For a regression, include the last working version if known. For documentation, link the page and say where you got stuck. Remove credentials and identifying details from logs and screenshots. [Discord](https://discord.gg/XwammuWCCj) is available for informal questions and tester coordination. Record technical decisions and results in the GitHub issue or PR.

## AI-assisted contributions

AI-assisted work is welcome. Understand and review the changes yourself, validate the behaviour you can check, and take responsibility for the submission. Follow the existing architecture, keep the scope focused and justify dependency changes. Avoid unreviewed generated work, speculative fixes and automated bulk submissions. Document what you actually tested and where you need help.

Contributions are made under the repository’s [existing licence](LICENSE). See the [licensing guide](docs/LICENSING.md#contributions) for the separate commercial reuse arrangements.
