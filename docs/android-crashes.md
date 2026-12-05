# Android crash diagnostics

Export the log ZIP from **About**. The native report includes the fault TID, signal, registers, caller candidates, VM breadcrumbs, and the session's library hashes. Compare the fault TID with the breadcrumb TID before attributing the fault to a script. The ZIP may contain device, game, and file names.

Use the session metadata in the crash report. `native-crash-previous.txt` can describe an earlier session than the latest engine log. A native failure can appear as `REASON_EXIT_SELF` with status 139 for SIGSEGV or 134 for SIGABRT.

## Symbolize

Use the exact ELF from the APK and its matching symbols. The tool checks SHA-256 and build IDs, then applies the recorded ELF load bias.

```sh
python3 tools/android/symbolize-crash.py native-crash.txt libopenbgi.so libopenbgi.so.debug \
  --addr2line /path/to/llvm-addr2line
```

Use `--module upstream` with `libopenbgi-arm64.so`, or `--module bridge` with `libopenbgi_compare.so`. Omit the debug file when the ELF contains symbols. Caller candidates can be incomplete if stack data or process mappings are unavailable. CI keeps the Android core's debug ELF as a separate artifact.
