# Contributing to Lottup AxeOS

Thanks for wanting to help. Bug fixes, new features, translations and reports from other Bitaxe models are all welcome.

## Before you start

* **Bugs that are also in official ESP-Miner** are best fixed there first, at [bitaxeorg/ESP-Miner](https://github.com/bitaxeorg/ESP-Miner). Lottup AxeOS picks the fix up with the next ESP-Miner release.
* **Bigger features:** open an issue first to talk it through, so your work fits where the project is going. The [roadmap](ROADMAP.md) shows what's planned.
* **Security problems:** please don't open a public issue or pull request. See [SECURITY.md](SECURITY.md).

## Keep upstream files light

Lottup AxeOS follows ESP-Miner closely and brings in each new release. Every change to an ESP-Miner file can turn into a merge conflict later, so:

* Put Lottup code in its own files where you can: `main/lottup/` for the firmware, `components/lottup-*`, `services/lottup-*` and the Lottup pages for the web interface.
* When an upstream file has to change, keep the change small and mark it with a `// Lottup AxeOS:` comment.

## Building and testing

You'll need ESP-IDF v6.0.2 or later (releases are built with v6.1) and Node.js. On Windows, use a path without spaces or accented letters.

```bash
idf.py build                      # firmware and web interface

cd main/http_server/axe-os
npm ci
npm run test:ci                   # web interface unit tests
```

Please add unit tests for new logic, and make sure the whole suite passes.

Changes that touch mining, tuning, power, the screen or the payout path also need a run on a real Bitaxe before they're merged. Say in the pull request what you tried it on. If you couldn't, say that too, and it will be tested before merging.

## Portuguese texts

The interface is translated on screen from English, using `main/http_server/axe-os/src/app/i18n/pt.ts`. Add every new English text there with its Portuguese (Portugal) version: exact texts in `PT_TEXTS`, texts with numbers or names in them in `PT_PATTERNS`. Keep technical words like hashrate, share, pool, MHz and mV as they are.

## Pull requests

* One topic per pull request, with a short description of what changes and how you tested it.
* A suggested changelog line in the description helps.
* Commit messages: a short summary line in plain English, like the existing history.

By contributing, you agree that your work is released under the [GPL-3.0](LICENSE), like the rest of the project.
