# Provenance of ported code

One CSV file per porting lane, `3rdparty/provenance/<lane>.csv`, so that lanes never edit the same file.
Add the row in the same commit as the ported code: one row per ported file and source patch.

```csv
our_file,source_repo,source_path,commit,origin,licence,date,changes,conflicts
```

| Column | Content |
|---|---|
| `our_file` | Path of the file in this repository |
| `source_repo` | Source repository, for example `https://github.com/CaptainLegbreak/Iblis-Engine` |
| `source_path` | Source file or full patch name in that repository |
| `commit` | 40-digit commit of the source repository |
| `origin` | Origin the source states for this code |
| `licence` | `GPL-3.0-only` or `MIT` |
| `date` | Date of our modification, `YYYY-MM-DD` |
| `changes` | Summary of what was changed |
| `conflicts` | Conflicts cleared (C1-C9), or `none` |

## Sources in use

| Source | Commit | Licence | Licence and notices here |
|---|---|---|---|
| `Iblis-Engine` | `515014b13e92bceeda884da80eb01051983c8fb1` | `GPL-3.0-only` | `LICENSE-GPL-3.0.txt`, `3rdparty/iblis-engine/` |
| `Iblis-2R-Debug` | `7b4dc083eff8a1782cb1411d35b40dcb6b419faf` | `MIT` | `3rdparty/iblis-2r-debug/` |

`Iblis-2R-Debug`'s FreeType and PCRE notices cover sources in its `queue/` folder, which are not used here, so
they are not included. A provenance row for `Iblis-2R-Debug` code says so in `conflicts`.

Never mix GPL and MIT ports in one file. A small ported block inside an engine file carries its header at the
block, and the file's expression becomes `AGPL-3.0-or-later AND GPL-3.0-only` (or `AND MIT`).
