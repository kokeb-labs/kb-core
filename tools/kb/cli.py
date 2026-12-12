# The kb command line: `kb catalog build`, `kb resolve`, `kb outdated`, `kb upgrade`, `kb sbom`, `kb image check`,
# `kb fetch`, `kb verify`, `kb board gen`, `kb dt fetch`, `kb dt gen`, `kb dt export`, `kb dt check`.
# Usage: tools/kb/README.md.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Command-line front end of the kb resolver."""

import argparse
import os
import sys

from . import (__version__, board, boardvectors, catalog, dmacheck, dmadata, dmagen, dtcaps, dtcheck, dtfetch, dtload,
               dtmem, dtviews, emit, export, imagecmd, kbtree, lock2, resolver, sbom, sbom2, sbomdiff, scope, upgrade,
               yamlio)

EXIT_OK = 0
EXIT_RESOLVE = 1   # the selection does not resolve, or the catalogue has problems
EXIT_USAGE = 2     # bad arguments or unreadable input
EXIT_OUTDATED = 3  # kb outdated: at least one component has a newer selectable version
EXIT_DIFFERENT = 3  # kb sbom diff --exit-code: the two SBOMs differ


def _write(path, text):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def _report(entries, stream, label):
    for e in entries:
        print(f"{label} {e['code']} {e['subject']}: {e['message']}", file=stream)


def cmd_catalog_build(args):
    kb_dir = args.kb_core_dir
    pinned = catalog.pins(kb_dir) if kb_dir else {}
    sources = []
    if args.online:
        names = args.repo or catalog.online_repos(args.org)
        for name in names:
            sources.append(catalog.online_source(args.org, name, pinned))
    for d in catalog.driver_dirs(args.drivers_dir or []):
        sources.append(catalog.local_source(d, args.org, pinned))
    kb_versions = catalog.kb_core_versions(kb_dir, args.include_head) if kb_dir else []
    cat, problems = catalog.build(sources, kb_versions)
    if args.platforms:
        facts = yamlio.load(args.platforms)
        catalog.apply_binding_facts(cat, (facts or {}).get("bindings") or {} if isinstance(facts, dict) else {})
    for p in problems:
        print(f"error: {p}", file=sys.stderr)
    text = emit.canonical_json(cat)
    if args.output == "-":
        sys.stdout.write(text)
    else:
        _write(args.output, text)
        print(f"kb: catalogue with {len(cat['drivers'])} driver(s), {len(kb_versions)} kb-core version(s): "
              f"{args.output}")
    return EXIT_RESOLVE if problems else EXIT_OK


def _write_files(files, output_dir):
    for name in sorted(files):
        path = os.path.join(output_dir, name)
        _write(path, files[name])
        if name == emit.FETCH_FILE:
            os.chmod(path, 0o755)


def _resolve_schema2(args):
    result = imagecmd.resolve(args.image, args.kb_core, args.catalog)
    _report(result["warnings"], sys.stderr, "warning")
    _report(result["errors"], sys.stderr, "error")
    if not result["ok"]:
        print(f"kb: {args.image} does not resolve ({len(result['errors'])} error(s))", file=sys.stderr)
        return EXIT_RESOLVE
    files = lock2.files(result["lock"])
    if args.output_dir is None:
        sys.stdout.write(files[emit.LOCK_FILE])
        return EXIT_OK
    _write_files(files, args.output_dir)
    print(f"kb: resolved {result['lock']['image']}: {', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def cmd_resolve(args):
    image = yamlio.load(args.image)
    if isinstance(image, dict) and image.get("schema") == 2:
        return _resolve_schema2(args)
    if args.catalog is None:
        raise yamlio.InputError("--catalog is needed for a schema-1 image")
    cat = catalog.load_any(yamlio.load(args.catalog), args.catalog)
    result = resolver.resolve(cat, image)
    _report(result["warnings"], sys.stderr, "warning")
    _report(result["errors"], sys.stderr, "error")
    if not result["ok"]:
        print(f"kb: {args.image} does not resolve ({len(result['errors'])} error(s))", file=sys.stderr)
        return EXIT_RESOLVE
    files = emit.files(result["lock"], args.layout)
    if args.output_dir is None:
        sys.stdout.write(files[emit.LOCK_FILE])
        return EXIT_OK
    _write_files(files, args.output_dir)
    print(f"kb: resolved {result['lock']['image']}: {', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def _lock_for(args):
    """The current lock: --lock, else kb-image.lock.yml beside the image (unless --no-lock), else none."""
    if args.no_lock:
        return None
    path = args.lock
    if path is None:
        beside = os.path.join(os.path.dirname(os.path.abspath(args.image)), emit.LOCK_FILE)
        if os.path.isfile(beside):
            path = beside
            print(f"kb: current versions from {path}", file=sys.stderr)
    return yamlio.load(path) if path else None


def _targets(values):
    out = {}
    for item in values or []:
        name, sep, version = item.partition("=")
        if not sep or not name or not version:
            raise yamlio.InputError(f"--to {item}: expected NAME=VERSION, e.g. kb-core=0.4.1 or bmp581=0.2.0")
        if name in out:
            raise yamlio.InputError(f"--to names {name} twice")
        out[name] = version
    return out


def _plan(args):
    targets = _targets(getattr(args, "to", None))
    image = yamlio.load(args.image)
    cat = catalog.load_any(yamlio.load(args.catalog), args.catalog)
    result = upgrade.plan(cat, image, _lock_for(args), targets, args.allow_rc)
    _report(result["warnings"], sys.stderr, "warning")
    _report(result["errors"], sys.stderr, "error")
    return result


def _outdated_table(rows):
    head = ("Component", "Current", "Upgrade to", "Change", "Breaking", "Newest release", "Newer rc", "Held back")
    body = [(r["name"], r["from"], r["to"] if r["change"] != "none" else "-", r["change"],
             "yes" if r["breaking"] else "no", r["newest_release"] or "-", r["newest_rc"] or "-",
             ", ".join(f"{h['version']} ({h['code']})" for h in r["held"]) or "-") for r in rows]
    widths = [max(len(row[i]) for row in [head, *body]) for i in range(len(head))]
    return "".join("  ".join(cell.ljust(widths[i]) for i, cell in enumerate(row)).rstrip() + "\n"
                   for row in [head, *body])


def cmd_outdated(args):
    result = _plan(args)
    if not result["ok"]:
        print(f"kb: cannot plan an upgrade of {args.image} ({len(result['errors'])} error(s))", file=sys.stderr)
        return EXIT_RESOLVE
    if args.json:
        sys.stdout.write(emit.canonical_json({"rows": result["rows"], "warnings": result["warnings"]}))
    else:
        sys.stdout.write(_outdated_table(result["rows"]))
    return EXIT_OUTDATED if any(r["change"] != "none" for r in result["rows"]) else EXIT_OK


def cmd_upgrade(args):
    result = _plan(args)
    if not result["ok"]:
        print(f"kb: {args.image} cannot be upgraded ({len(result['errors'])} error(s))", file=sys.stderr)
        return EXIT_RESOLVE
    files = upgrade.files(result, args.allow_rc, args.layout)
    if args.output_dir is None:
        sys.stdout.write(files[upgrade.REPORT_FILE])
        return EXIT_OK
    for name in sorted(files):
        path = os.path.join(args.output_dir, name)
        _write(path, files[name])
        if name == emit.FETCH_FILE:
            os.chmod(path, 0o755)
    changed = sum(1 for r in result["rows"] if r["change"] != "none")
    print(f"kb: upgraded {result['lock']['image']} ({changed} component(s) changed): "
          f"{', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def _lock2_beside(image):
    """The schema-2 lock beside the image file."""
    path = os.path.join(os.path.dirname(os.path.abspath(image)), emit.LOCK_FILE)
    lock = yamlio.load(path)
    if not isinstance(lock, dict) or lock.get("schema") != 2:
        raise yamlio.InputError(f"{path}: not a kb lock (schema 2); run kb resolve")
    return lock


def _top(args):
    top = kbtree.git(args.repo or os.path.dirname(os.path.abspath(args.image)), "rev-parse", "--show-toplevel")
    if top is None:
        raise yamlio.InputError("not inside a git repository; use --repo")
    return top


def _report_findings_v(findings):
    for f in findings:
        print(f"error {f['code']} {f['subject']}: {f['message']}", file=sys.stderr)


def cmd_fetch(args):
    findings = imagecmd.fetch(_lock2_beside(args.image), _top(args))
    _report_findings_v(findings)
    if not findings:
        print("kb: every source in the lock is initialised at its pinned commit")
    return EXIT_RESOLVE if findings else EXIT_OK


def cmd_verify(args):
    findings = imagecmd.verify(args.image, _top(args), args.kb_core, args.catalog)
    _report_findings_v(findings)
    if not findings:
        print(f"kb: {args.image}: the lock matches the image and the gitlinks")
    return EXIT_RESOLVE if findings else EXIT_OK


def _load_lock2(path):
    lock = yamlio.load(path)
    if not lock2.is_lock(lock):
        raise yamlio.InputError(f"{path}: not a kb lock (schema 2); run kb resolve")
    return lock


def cmd_export(args):
    lock = _load_lock2(args.lock)
    top = kbtree.git(args.repo or os.path.dirname(os.path.abspath(args.lock)), "rev-parse", "--show-toplevel")
    if top is None:
        raise yamlio.InputError("not inside a git repository; use --repo")
    result, findings = export.export(lock, top, args.archive)
    _report_findings_v(findings)
    if findings:
        print(f"kb: {args.lock}: nothing written ({len(findings)} finding(s))", file=sys.stderr)
        return EXIT_RESOLVE
    print(f"kb: {result['files']} files in {result['archive']} (sha256 {result['sha256']}); manifest {result['manifest']}")
    return EXIT_OK


def cmd_scope(args):
    table = scope.rows(_load_lock2(args.lock))
    _emit(emit.canonical_json(table) if args.json else scope.text(table), args.output)
    pending = scope.unreleased(table)
    if args.strict and pending:
        print(f"kb: {len(pending)} in-scope part(s) are not release pins ({', '.join(r['name'] for r in pending)}) and "
              "--strict is set", file=sys.stderr)
        return EXIT_RESOLVE
    return EXIT_OK


def _created(args):
    if args.created:
        return args.created
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    if epoch and epoch.isdigit():
        import datetime

        return datetime.datetime.fromtimestamp(int(epoch), datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    return None


def _sbom_document(path):
    """The CycloneDX document in ``path``: an SBOM as written by kb sbom, or a schema-2 lock (turned into one)."""
    doc = yamlio.load(path)
    return sbom2.cyclonedx(doc) if lock2.is_lock(doc) else doc


def cmd_sbom_diff(args, paths):
    if len(paths) != 2:
        raise yamlio.InputError("kb sbom diff: name the old and the new SBOM (or schema-2 lock)")
    try:
        result = sbomdiff.diff(_sbom_document(paths[0]), _sbom_document(paths[1]))
    except sbomdiff.NotAnSbom as exc:
        raise yamlio.InputError(f"kb sbom diff: {exc}") from None
    _emit(emit.canonical_json(result) if args.json else sbomdiff.text(result), args.output)
    return EXIT_DIFFERENT if args.exit_code and sbomdiff.different(result) else EXIT_OK


def cmd_sbom(args):
    if args.inputs[0] == "diff":
        return cmd_sbom_diff(args, args.inputs[1:])
    if len(args.inputs) != 1:
        raise yamlio.InputError("kb sbom: name one lock (or `diff OLD NEW`)")
    args.lock = args.inputs[0]
    lock = yamlio.load(args.lock)
    created = _created(args)
    if isinstance(lock, dict) and lock.get("schema") == 2:
        if not lock2.is_lock(lock):
            raise yamlio.InputError(f"{args.lock}: a schema-2 image, not a lock; run kb resolve first")
        if args.format != "cyclonedx":
            raise yamlio.InputError("an SBOM of a schema-2 lock is written as CycloneDX only (--format cyclonedx)")
        return _emit(emit.canonical_json(sbom2.cyclonedx(lock, created)), args.output)
    if not isinstance(lock, dict) or lock.get("schema") != 1:
        raise yamlio.InputError(f"{args.lock}: not a kb lock (schema 1 or 2)")
    cat = yamlio.load(args.catalog) if args.catalog else None
    doc = (sbom.cyclonedx(lock, created, cat) if args.format == "cyclonedx" else sbom.spdx(lock, created, cat))
    return _emit(emit.canonical_json(doc), args.output)


def _emit(text, output):
    if output in (None, "-"):
        sys.stdout.write(text)
    else:
        _write(output, text)
    return EXIT_OK


def _board_result(args):
    """Check args.board against the routing data; (board document, result)."""
    doc = board.load(args.board)
    data = dmadata.load_dir(args.data_dir)
    sdkconfig = None
    if args.sdkconfig:
        try:
            with open(args.sdkconfig, encoding="utf-8") as fh:
                sdkconfig = dmacheck.parse_sdkconfig(fh.read())
        except OSError as exc:
            raise yamlio.InputError(f"{args.sdkconfig}: {exc.strerror}") from None
    drivers = yamlio.load(args.drivers) if args.drivers else None
    return doc, dmacheck.check(doc, data, sdkconfig=sdkconfig, drivers=drivers)


def _report_findings(result):
    for f in result["findings"]:
        print(f"{f['severity']} {f['code']} {f['subject']}: {f['message']}", file=sys.stderr)


def cmd_image_check(args):
    if args.selftest:
        return boardvectors.selftest(dmadata.load_dir(args.data_dir))
    if not args.board:
        raise yamlio.InputError("kb image check: name a board file, or use --selftest")
    _, result = _board_result(args)
    if args.json:
        sys.stdout.write(emit.canonical_json(result))
    else:
        _report_findings(result)
    errors = sum(1 for f in result["findings"] if f["severity"] == "error")
    if not result["ok"]:
        print(f"kb: {args.board} does not check ({errors} error(s))", file=sys.stderr)
        return EXIT_RESOLVE
    warnings = len(result["findings"])
    if args.strict and warnings:
        print(f"kb: {args.board} has {warnings} warning(s) and --strict is set", file=sys.stderr)
        return EXIT_RESOLVE
    if not args.json:
        print(f"kb: {args.board} checks ok" + (f" ({warnings} warning(s))" if warnings else ""))
    return EXIT_OK


def cmd_board_gen(args):
    doc, result = _board_result(args)
    _report_findings(result)
    if not result["ok"]:
        print(f"kb: {args.board} does not check: nothing generated", file=sys.stderr)
        return EXIT_RESOLVE
    files = dmagen.generate(doc, result)
    for name in sorted(files):
        _write(os.path.join(args.output_dir, name), files[name])
    print(f"kb: generated {', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def stale_files(files, output_dir):
    """The generated file names whose committed copy in `output_dir` is missing or differs."""
    stale = []
    for name in sorted(files):
        path = os.path.join(output_dir, name)
        try:
            with open(path, encoding="utf-8", newline="") as fh:
                same = fh.read() == files[name]
        except OSError:
            same = False
        if not same:
            stale.append(name)
    return stale


def cmd_dt_gen(args):
    dt = dtload.load(args.layers, args.include or [], args.cpp)
    files, errors = dtcaps.generate(dt, args.layers, dtcaps.load_data(args.data_dir), args.domain)
    for e in errors:
        print(f"error: {e}", file=sys.stderr)
    if errors:
        print("kb: the tree does not give the capabilities: nothing generated", file=sys.stderr)
        return EXIT_RESOLVE
    if args.check:
        stale = stale_files(files, args.output_dir)
        for name in stale:
            print(f"error: {os.path.join(args.output_dir, name)} is stale or missing: run kb dt gen", file=sys.stderr)
        if stale:
            return EXIT_RESOLVE
        print(f"kb: {', '.join(sorted(files))} in {args.output_dir} are up to date")
        return EXIT_OK
    for name in sorted(files):
        _write(os.path.join(args.output_dir, name), files[name])
    print(f"kb: generated {', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def cmd_dt_export(args):
    dt = dtload.load(args.layers, args.include or [], args.cpp)
    files, errors = dtviews.views(dt, args.layers, dtcaps.load_data(args.data_dir), args.domain)
    for e in errors:
        print(f"error: {e}", file=sys.stderr)
    if errors:
        print("kb: the tree does not give the views: nothing written", file=sys.stderr)
        return EXIT_RESOLVE
    if args.check:
        stale = stale_files(files, args.output_dir)
        for name in stale:
            print(f"error: {os.path.join(args.output_dir, name)} is stale or missing: run kb dt export", file=sys.stderr)
        if stale:
            return EXIT_RESOLVE
        print(f"kb: {', '.join(sorted(files))} in {args.output_dir} are up to date")
        return EXIT_OK
    for name in sorted(files):
        _write(os.path.join(args.output_dir, name), files[name])
    print(f"kb: wrote {', '.join(sorted(files))} in {args.output_dir}")
    return EXIT_OK


def cmd_dt_check(args):
    requires, lines, problems = {"schema": 1}, {}, []
    if args.requires:
        requires, lines = dtcheck.load_with_lines(args.requires)
        problems += dtcheck.validate_requires(requires, args.requires, lines)
    images = None
    if args.image:
        image, image_lines = dtcheck.load_with_lines(args.image)
        problems += dtcheck.validate_images(image, args.image, image_lines)
        images = image.get("images") if isinstance(image, dict) else None
    if problems:
        raise yamlio.InputError("bad input:\n" + "\n".join(problems))
    dt = dtload.load(args.layers, args.include or [], args.cpp)
    findings = dtmem.check_partitions(dt) + dtmem.check_ram(dt)
    if args.requires:
        findings += dtcheck.check_needs(dt, dtcaps.load_data(args.data_dir), requires, args.requires, lines)
    if images is not None:
        findings += dtcheck.check_domains_per_core(images, requires.get("max_domains_per_core", 1), args.image,
                                                   image_lines)
    findings = dtcheck.sort_findings(findings)
    if args.json:
        sys.stdout.write(emit.canonical_json({"ok": not findings, "findings": findings}))
    else:
        for f in findings:
            print(dtcheck.format_finding(f), file=sys.stderr)
        print("kb dt check: " + (f"{len(findings)} finding(s)" if findings else "clean"),
              file=sys.stderr if findings else sys.stdout)
    return EXIT_RESOLVE if findings else EXIT_OK


def cmd_dt_fetch(args):
    if args.verify:
        problems = dtfetch.verify(args.dest)
        for p in problems:
            print(f"error: {p}", file=sys.stderr)
        if problems:
            return EXIT_RESOLVE
        print(f"kb: {args.dest} matches its lock and the pin")
        return EXIT_OK
    lock = dtfetch.fetch(args.dest)
    for p in lock["missing"]:
        print(f"warning: {p} is not in Zephyr {lock['tag']}", file=sys.stderr)
    print(f"kb: Zephyr {lock['tag']} ({lock['commit']}): {len(lock['files'])} file(s) in {args.dest}, "
          f"lock {dtfetch.LOCK_NAME}")
    return EXIT_OK


def _dt_tree_args(p):
    p.add_argument("layers", nargs="+", help="the layers in merge order: SoC .dtsi, board .dts, shields, overlays")
    p.add_argument("-I", "--include", action="append", metavar="DIR", help="an include folder (repeatable)")
    p.add_argument("--cpp", metavar="CC", help="the C preprocessor (default: $CC, then cc, gcc, clang)")
    p.add_argument("--data-dir", metavar="DIR", help="capability data folder (default: tools/kb/data/caps)")


def parser():
    p = argparse.ArgumentParser(prog="kb",
                                description="Catalogue, resolver, upgrades and SBOMs of kb-core images (ADR-0014).")
    p.add_argument("--version", action="version", version=f"kb {__version__}")
    sub = p.add_subparsers(dest="command", required=True)

    cat = sub.add_parser("catalog", help="the catalogue of drivers, ports, RTOS and kb-core versions")
    cat_sub = cat.add_subparsers(dest="catalog_command", required=True)
    build = cat_sub.add_parser("build", help="build catalog.json from driver clones (offline) or GitHub (online)")
    build.add_argument("--drivers-dir", action="append", metavar="DIR",
                       help="a driver clone, or a folder of driver-* clones (repeatable)")
    build.add_argument("--online", action="store_true", help="read tags and driver.yml with gh api")
    build.add_argument("--org", default="kokeb-labs-drivers", help="organisation of the drivers (default: %(default)s)")
    build.add_argument("--repo", action="append", metavar="NAME", help="with --online: only these repositories")
    build.add_argument("--kb-core-dir", metavar="DIR", help="a kb-core clone: its tags and drivers.lock.yml pins")
    build.add_argument("--include-head", action="store_true",
                       help="add the kb-core working revision as an unreleased (dev) version")
    build.add_argument("--platforms", metavar="FILE",
                       help="binding facts (requires_owner) from the configurator's platforms.json, until a release has them")
    build.add_argument("-o", "--output", default="catalog.json", help="output file, - for stdout")
    build.set_defaults(func=cmd_catalog_build)

    res = sub.add_parser("resolve", help="resolve kb-image.yml into a lock, presets, kb_image.cmake, kb-fetch.sh")
    res.add_argument("image", help="kb-image.yml (or .json)")
    res.add_argument("--catalog", help="catalog.json from kb catalog build or a release (schema 1: needed; "
                     "schema 2: optional, its SHA-256 goes into the lock)")
    res.add_argument("--layout", choices=emit.LAYOUTS, default=emit.EXTERNAL,
                     help="schema 1: external (default) or firmware (a HAL: kb-core is the submodule firmware/kb-core)")
    res.add_argument("--kb-core", metavar="DIR", help="schema 2: the kb-core checkout (default: the one this tool is in)")
    res.add_argument("-o", "--output-dir", help="write every file here; without it the lock goes to stdout")
    res.set_defaults(func=cmd_resolve)

    def plan_args(sp):
        sp.add_argument("image", help="kb-image.yml (or .json) of the project")
        sp.add_argument("--catalog", required=True,
                        help="catalog.json from kb catalog build or a release, or the configurator's data/catalog.json")
        sp.add_argument("--lock", help="the project's current kb-image.lock.yml (default: the one beside the image)")
        sp.add_argument("--no-lock", action="store_true", help="ignore any lock: unnamed versions are today's defaults")
        sp.add_argument("--allow-rc", action="store_true", help="also pick release candidates")
        sp.add_argument("--layout", choices=emit.LAYOUTS, default=emit.EXTERNAL, help="as for kb resolve")

    out = sub.add_parser("outdated", help="list the newer catalogued versions an image can move to")
    plan_args(out)
    out.add_argument("--json", action="store_true", help="the plan's rows and warnings as JSON")
    out.set_defaults(func=cmd_outdated)

    up = sub.add_parser("upgrade", help="write the upgraded kb-image.yml, its lock and files, and kb-upgrade.md")
    plan_args(up)
    up.add_argument("--to", action="append", metavar="NAME=VERSION",
                    help="move kb-core, port-<family> or a driver to exactly this version (repeatable)")
    up.add_argument("-o", "--output-dir", help="write every file here (. for the project itself); "
                    "without it the upgrade report goes to stdout")
    up.set_defaults(func=cmd_upgrade)

    for name, func, text in (("fetch", cmd_fetch, "initialise the submodules a schema-2 lock lists, at their pinned commits"),
                             ("verify", cmd_verify, "check a schema-2 lock: fresh resolve gives the same bytes, gitlinks match")):
        sp = sub.add_parser(name, help=text)
        sp.add_argument("image", help="the board's kb-image.yml (its lock is beside it)")
        sp.add_argument("--repo", metavar="DIR", help="the HAL repository (default: the one holding the image)")
        if name == "verify":
            sp.add_argument("--kb-core", metavar="DIR", help="the kb-core checkout (default: the one this tool is in)")
            sp.add_argument("--catalog", help="check the lock's catalogue digest against this file")
        sp.set_defaults(func=func)

    ex = sub.add_parser("export", help="write a reproducible source archive of the sources a schema-2 lock pins")
    ex.add_argument("lock", help="kb-image.lock.yml")
    ex.add_argument("--archive", required=True, metavar="DIR|FILE.tar.gz",
                    help="a folder (writes <image>-sources.tar.gz and <image>-sources.manifest.json) or a .tar.gz file name")
    ex.add_argument("--repo", metavar="DIR", help="the HAL repository (default: the one holding the lock)")
    ex.set_defaults(func=cmd_export)

    sc = sub.add_parser("scope", help="which parts of a schema-2 image a safety, MISRA or coverage claim covers")
    sc.add_argument("lock", help="kb-image.lock.yml")
    sc.add_argument("--json", action="store_true", help="the rows as JSON instead of a table")
    sc.add_argument("--strict", action="store_true", help="exit 1 when an in-scope part is a release candidate or revision")
    sc.add_argument("-o", "--output", help="output file, - for stdout")
    sc.set_defaults(func=cmd_scope)

    sb = sub.add_parser("sbom", help="CycloneDX 1.6 or SPDX 2.3 JSON of a lock; `sbom diff OLD NEW` compares two SBOMs")
    sb.add_argument("inputs", nargs="+", metavar="LOCK | diff OLD NEW",
                    help="kb-image.lock.yml, or `diff` and two SBOMs (or schema-2 locks)")
    sb.add_argument("--json", action="store_true", help="diff: the result as JSON instead of text")
    sb.add_argument("--exit-code", action="store_true", help="diff: exit 3 when the two SBOMs differ")
    sb.add_argument("--format", choices=("cyclonedx", "spdx"), default="cyclonedx")
    sb.add_argument("--created", help="creation time (ISO 8601, UTC); default SOURCE_DATE_EPOCH, else none/epoch")
    sb.add_argument("--catalog", help="catalog.json whose versions carry known-vulnerability scans (osv)")
    sb.add_argument("-o", "--output", help="output file, - for stdout")
    sb.set_defaults(func=cmd_sbom)

    img = sub.add_parser("image", help="checks on an image's board (DMA resources: rules R1 to R15, ADR-0033)")
    img_sub = img.add_subparsers(dest="image_command", required=True)
    chk = img_sub.add_parser("check", help="check a board.yml against the DMA routing data of its part")
    chk.add_argument("board", nargs="?", help="board.yml (or .json)")
    chk.add_argument("--sdkconfig", metavar="FILE", help="the image's sdkconfig (rule R13)")
    chk.add_argument("--drivers", metavar="FILE", help="YAML or JSON {driver: {max_frame_bytes: N}} (rule R9)")
    chk.add_argument("--data-dir", metavar="DIR", help="routing data folder (default: tools/kb/data/dma)")
    chk.add_argument("--json", action="store_true", help="the result (ok, findings, resolved) as JSON on stdout")
    chk.add_argument("--strict", action="store_true", help="a warning fails the check too (exit 1)")
    chk.add_argument("--selftest", action="store_true",
                     help="run every board vector (tests/resolver/vectors/board/); exit 0 only if all hold")
    chk.set_defaults(func=cmd_image_check)

    brd = sub.add_parser("board", help="files generated from a board (ADR-0033)")
    brd_sub = brd.add_subparsers(dest="board_command", required=True)
    gen = brd_sub.add_parser("gen", help="write board_dma.hpp/.cpp, kb_dma.ld, board_mpu.hpp and the DMA report")
    gen.add_argument("board", help="board.yml (or .json); it must check ok")
    gen.add_argument("-o", "--output-dir", required=True, help="write the files here")
    gen.add_argument("--sdkconfig", metavar="FILE", help="the image's sdkconfig (rule R13)")
    gen.add_argument("--drivers", metavar="FILE", help="YAML or JSON {driver: {max_frame_bytes: N}} (rule R9)")
    gen.add_argument("--data-dir", metavar="DIR", help="routing data folder (default: tools/kb/data/dma)")
    gen.set_defaults(func=cmd_board_gen)

    dtp = sub.add_parser("dt", help="the devicetree of a board (ADR-0034): capabilities and their checks")
    dt_sub = dtp.add_subparsers(dest="dt_command", required=True)
    dfet = dt_sub.add_parser("fetch", help="sparse clone of the pinned Zephyr devicetree sources into a new folder")
    dfet.add_argument("dest", help="a new or empty folder outside kb-core")
    dfet.add_argument("--verify", action="store_true", help="check an earlier fetch against its lock and the pin")
    dfet.set_defaults(func=cmd_dt_fetch)
    dgen = dt_sub.add_parser("gen", help="write kb_dt_<domain>.hpp (kb::dt::caps, kb::dt::mem) for each domain")
    _dt_tree_args(dgen)
    dgen.add_argument("-o", "--output-dir", required=True, help="write the headers here (with --check: compare)")
    dgen.add_argument("--domain", action="append", metavar="D", help="only this domain (repeatable)")
    dgen.add_argument("--check", action="store_true", help="write nothing; exit 1 when a committed header is stale")
    dgen.set_defaults(func=cmd_dt_gen)
    dexp = dt_sub.add_parser("export", help="memory-map views: partitions JSON, ESP-IDF partitions.csv, linker "
                                            "fragment and memory-map table per domain")
    _dt_tree_args(dexp)
    dexp.add_argument("-o", "--output-dir", required=True, help="write the files here (with --check: compare)")
    dexp.add_argument("--domain", action="append", metavar="D", help="only this domain (repeatable)")
    dexp.add_argument("--check", action="store_true", help="write nothing; exit 1 when a committed file is stale")
    dexp.set_defaults(func=cmd_dt_export)
    dchk = dt_sub.add_parser("check", help="KB-DT-CAP-001 to -004: layout of the tree, a HAL's needs, domains per core")
    _dt_tree_args(dchk)
    dchk.add_argument("--requires", metavar="FILE", help="the HAL's requires.yaml (KB-DT-CAP-001)")
    dchk.add_argument("--image", metavar="FILE", help="kb-image.yml with images: (core, domains) for KB-DT-CAP-002")
    dchk.add_argument("--json", action="store_true", help="the result (ok, findings) as JSON on stdout")
    dchk.set_defaults(func=cmd_dt_check)
    return p


def main(argv=None):
    args = parser().parse_args(argv)
    try:
        return args.func(args)
    except (yamlio.InputError, catalog.CatalogError) as exc:
        print(f"kb: {exc}", file=sys.stderr)
        return EXIT_USAGE
