// true -- exit 0, and nothing else: a script's always-succeeding command (`while true`, `cmd || true`).
//
// EVERY ARGUMENT IS IGNORED, `--help` too: POSIX's true takes no options and a script may hand it anything,
// so it uses no option table (echo's reason). BSD's does the same; GNU's answers --help only when alone.
int main(void) { return 0; }
