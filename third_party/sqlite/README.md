# SQLite

The SQLite amalgamation, public domain, from https://sqlite.org/download.html:

- Version: 3.54.1 (`sqlite-amalgamation-3540100.zip`)
- SHA3-256 of the zip: `92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30`

Only `sqlite3.c` and `sqlite3.h` are kept. Compiled into Kabelpost.Core from M1
with FTS5 enabled (DESIGN.md section 7). To update, replace both files from a
newer amalgamation and update the version and hash above.
