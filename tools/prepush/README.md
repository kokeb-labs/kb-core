# prepush

One command before every push that touches the site, the catalogue or a release: it derives the generated data that
goes stale, then verifies what CI checks about it, so CI is not where staleness is found.

```text
python3 tools/prepush/prepush.py            smoke stage, then full stage
python3 tools/prepush/prepush.py --smoke    the cheap offline stage only (seconds)
python3 tools/prepush/prepush.py --fix      regenerate what is stale, in dependency order, then verify again
python3 tools/prepush/prepush.py --offline  skip the clones and the catalogue; the run says what it did not check
```

It exits 0 only when nothing is stale. Otherwise it exits 1 and prints, for every stale item, what is stale and the
command that fixes it. `tools/preflight.sh` (compilers, lint, containers) is separate and complementary.

| Stage | Checks | Needs |
| --- | --- | --- |
| smoke | SRI hashes, `offline.html`, evidence data and page, a release tag without its evidence file, vulnerability snapshot and its outputs, the unit tests of these tools | nothing (offline) |
| full | fresh clones of every public driver repository, the catalogue built from them (`--online`), SRI and `offline.html` again, `node --test configurator/tests/*.test.mjs`, the page in headless Chrome | `gh` signed in, node, Chrome |

A smoke failure stops the run: the full stage is not started on a tree already known to be stale.

The clones live in `../.kb-prepush/drivers` (override with `--drivers-root`), outside the repository. Each run
fetches every tag and branch of each clone (and removes tags that no longer exist), and drops clones of repositories
that are no longer public. A local clone with a missing tag once gave the catalogue `tag-online` where CI says `tag`.

`manifest.json` lists the commands. Each entry that CI also runs names its workflow in `ci`, and
`tests/test_prepush.py` fails when that workflow no longer contains the command. Add a CI step and its manifest entry
together. `tests/run.py` runs the tests (no network; `gh` and the clones are faked).
