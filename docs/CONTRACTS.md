# Checking the tool inventory

Run this during upgrade planning and before publishing a changed client. Use a fresh Python process with the package's normal dependencies. The check lists tools against a mock studio and a temporary mailbox. It never dispatches a tool or invokes the native generator.

```console
python -B scripts/check_contracts.py
python -B -m unittest discover -s tests -p test_contract_inventory.py -v
```

The same script works with `cubase_mcp/` and `client/cubase_mcp/`. Use `--root CHECKOUT` to review another source tree against the current inventory. The source tree must contain its native sources. Keep the existing source-integrity checks, behavior tests and installed-package catalog probe.

When the public tool list changes, use the candidate wheel in an isolated environment for the existing stdio probe. Write to a new path and review the catalog before updating `docs/tools.full.json`.

```console
python -B scripts/catalog.py --profile full --json candidate.full.json
python -B scripts/check_contracts.py --catalog candidate.full.json
```

After staging a native build, retain its generated text with private build evidence outside the source tree. Check the actual declarations in that unit before testing the build.

```console
python -B scripts/check_contracts.py --generated BUILD/multi_bridge.inc
```

## Reviewing changes

A change to a name, path, choice, access hint or profile produces a named difference and exit code 1. The proposal command writes a new file and still reports differences. It never updates the baseline.

```console
python -B scripts/check_contracts.py --proposal candidate.inventory.json
git diff --no-index tests/tool_inventory.json candidate.inventory.json
```

1. Check the changed names in the source and the public help. Review aliases, batch availability, read/write behavior in every mode and the corresponding receipt test. Verify intentional removals against the replacement path.
2. Each enumerated input and action inherits its tool's functional owner and status. Assign a known owner for new tools. The status `declared` means the interface is visible in source. Record host verification separately for each build. Neither owner nor status can be empty.
3. Apply the reviewed portions to `tests/tool_inventory.json` and run the checks again. Keep this inventory and its tests out of runtime code.

## What the comparison covers

- `profiles` and `background` record actual visibility for core, full and maintenance. `batch` reflects the server's exclusions. A tool's access hint covers all modes. For example, meter audition controls transport even though a plain meter sample observes it.
- `fields` lists paths, input types and required fields (marked `!` in their respective branches). `[]` means an array item. `{}` means a typed dictionary value. `choices` contains enum and constant choices. `accepted_fields` and `accepted_choices` record additional input model details omitted or simplified by schema compaction. The same path can occur in several alternatives. Its type and choice sets are combined.
- Open dictionaries have no declared subfields. The top-level synth job dispatcher and Init shorthand are checked separately. Free-form job bodies, arbitrary batch payloads, bounds, defaults, text and cross-field validation still need focused behavioral tests.
- Native checks compare the source declarations with the optional generated unit, the client capability predicate and both read-batch registries. `ordinary` lists operations outside the read-batch registry, including diagnostics. `implicit_reads` lists read-batch identifiers outside the diagnostic operation list. Native declaration coverage alone gives no evidence that a route succeeds on a host.

On a checkout that ships a public catalog, the inventory test also compares the tool table in `docs/TOOLS.md`. Each tool should have one row showing the first profile that exposes it and whether the server advertises a read-only hint. Run these checks from the matching source checkout. The source check detects a stale Python import from another working directory. To inspect a wheel on its own, use the separate stdio catalog probe.
