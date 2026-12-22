# src/common/meson.build — shared internal helpers (log, etc.)

lagfx_sources += files(
  'run_id.c',          # LAGFX_RUN_ID sanitizing for the log's first line / bundle state
  'crash_handler.c',   # SIGSEGV/SIGBUS/SIGABRT diagnostic → named crashing fn
  'write_tag.c',       # thread-local label of the library code path inside a shell.write_memory call (host write-shadow ledger)
)
