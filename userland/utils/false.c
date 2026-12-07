// false -- exit 1, and nothing else: a script's always-failing command (`until false`, a test's stand-in).
//
// EVERY ARGUMENT IS IGNORED, `--help` too: POSIX's false takes no options and a script may hand it anything,
// so it uses no option table (echo's reason). BSD's does the same; GNU's answers --help only when alone.
int main(void) { return 1; }
