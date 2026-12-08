// What ThreadSanitizer should not report, built into the tests and fuzzers of
// the TSan build.
//
// Trees share nodes across threads, as tree-sitter allows: the nodes do not
// change and their reference counts are atomic. But tree-sitter also looks at
// a count with a plain read, in assertions and to see whether a node has a
// single owner, and copies it along when it clones a node. Another thread may
// be changing the count at that moment. It does no harm: a thread that sees 1
// holds the only reference, and a clone gets a count of its own.
//
// race_top only matches the function that does the read itself, so races on
// the trees found anywhere else are still reported.

const char *__tsan_default_suppressions(void);

__attribute__((visibility("default"), used)) const char *__tsan_default_suppressions(void) {
    return "race_top:^ts_subtree_retain$\n"
           "race_top:^ts_subtree_release$\n"
           "race_top:^ts_subtree_make_mut$\n"
           "race_top:^ts_subtree_compress$\n"
           "race_top:^ts_parser__balance_subtree$\n"
           "race:^ts_subtree_clone$\n"; // the read is in memcpy
}
