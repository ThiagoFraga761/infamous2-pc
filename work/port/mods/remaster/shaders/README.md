Shader patches the remaster mod ships (docs/REMASTER.md, "Shader patches").

Each file is named after the decompiled shader it edits, `ps_<16 hex>.patch`
or `vs_<16 hex>.patch`, and holds only `@@ find` / `@@ replace` / `@@ end`
blocks: a few anchor lines and the new code, never a whole game shader. A file
of the same name in `user/shaders/` wins over the one here. The name is a
hash of the decompiler's text, so a change to the decompiler that rewrites a
program's text orphans its patch (the log then shows no "applied" line for it).
