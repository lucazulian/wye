#include "test.h"
#include "receipt_writer.h"

#include "office/receipt.h"

#include <string.h>

static const char *const k_summary[] = {
    "",
    "           RICHIESTA DI PAGAMENTO TELEMATICO - ESITO DEL VERSAMENTO",
    "",
    "Situazione dei pagamenti telematici con protocollo 26011523410211165",
    "Pagamenti in ATTESA di esito                            :    11",
};
static const char *const k_payment[] = {
    "Protocollo del pagamento : 26011523410211165 prog. 000001",
    "Importo versamento       :               0,00",
};

TEST(receipt_reads_the_text_of_each_record) {
    Arena *a = arena_new(0);
    Str text = str_fmt(a, "%.*s\r\n%.*s\r\n",
                       STR_ARG(receipt_record(a, 'P', ' ', k_summary, ARRAY_LEN(k_summary), true)),
                       STR_ARG(receipt_record(a, 'Q', 'P', k_payment, ARRAY_LEN(k_payment), true)));
    CHECK_EQ(receipt_record(a, 'P', ' ', k_summary, 5, true).len, 2000);
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, text, &r, &error));
    // The blank line the text starts with is left out; those inside it stay, as the columns do.
    CHECK_STR(r.markdown, S("```\n"
                            "           RICHIESTA DI PAGAMENTO TELEMATICO - ESITO DEL VERSAMENTO\n"
                            "\n"
                            "Situazione dei pagamenti telematici con protocollo 26011523410211165\n"
                            "Pagamenti in ATTESA di esito                            :    11\n"
                            "```\n"
                            "\n"
                            "```\n"
                            "Protocollo del pagamento : 26011523410211165 prog. 000001\n"
                            "Importo versamento       :               0,00\n"
                            "```\n"));
    CHECK_EQ(r.blocks, 2);
    CHECK_EQ(r.file_rows[0], 0);
    CHECK_EQ(r.file_rows[1], 1);
    CHECK_EQ(r.markdown_rows[0], 0);
    CHECK_EQ(r.markdown_rows[1], 7);
    arena_free(a);
}

TEST(receipt_text_ends_at_the_mark_f) {
    Arena *a = arena_new(0);
    static const char *const lines[] = {"Il pagamento e' stato annullato"};
    Str record = receipt_record(a, 'R', ' ', lines, 1, true);
    // What follows the end in the padding of the record is not text.
    char *bytes = (char *)record.ptr;
    memcpy(bytes + 160 + 3 * 80 + 1, "NOT TEXT", 8);
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, record, &r, &error));
    CHECK_STR(r.markdown, S("```\nIl pagamento e' stato annullato\n```\n"));
    arena_free(a);
}

TEST(receipt_reads_records_cut_short_and_lines_ending_in_lf) {
    Arena *a = arena_new(0);
    // Some receipts come with the spaces at the end of each record taken away, and LF alone.
    Str text =
        str_fmt(a, "%.*s\n%.*s\n",
                STR_ARG(receipt_record(a, 'P', ' ', k_summary, ARRAY_LEN(k_summary), false)),
                STR_ARG(receipt_record(a, 'Q', 'P', k_payment, ARRAY_LEN(k_payment), false)));
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, text, &r, &error));
    CHECK_EQ(r.blocks, 2);
    CHECK(str_find(r.markdown, S("Importo versamento       :               0,00\n```\n")) !=
          STR_NPOS);
    // A record with no room left for its text, nor its end, is still one.
    CHECK(receipt_read(a, S("26011523410211165P         I24A0"), &r, &error));
    CHECK_EQ(r.blocks, 0);
    CHECK_STR(r.markdown, S(""));
    arena_free(a);
}

TEST(receipt_record_without_text_has_no_block) {
    Arena *a = arena_new(0);
    Str text =
        str_fmt(a, "%.*s\r\n\r\n%.*s\r\n", STR_ARG(receipt_record(a, 'P', ' ', NULL, 0, true)),
                STR_ARG(receipt_record(a, 'Q', 'P', k_payment, ARRAY_LEN(k_payment), true)));
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, text, &r, &error));
    CHECK_EQ(r.blocks, 1);
    CHECK_EQ(r.file_rows[0], 2); // the empty line between is counted
    CHECK_EQ(r.markdown_rows[0], 0);
    CHECK_EQ(receipt_file_row(&r, 0), 2);
    arena_free(a);
}

TEST(receipt_file_row_is_that_of_the_block_a_line_is_in) {
    Arena *a = arena_new(0);
    Str text = str_fmt(a, "%.*s\n%.*s\n%.*s\n",
                       STR_ARG(receipt_record(a, 'P', ' ', k_summary, ARRAY_LEN(k_summary), true)),
                       STR_ARG(receipt_record(a, 'P', ' ', NULL, 0, true)),
                       STR_ARG(receipt_record(a, 'Q', 'P', k_payment, ARRAY_LEN(k_payment), true)));
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, text, &r, &error));
    CHECK_EQ(r.blocks, 2);
    CHECK_EQ(receipt_file_row(&r, 0), 0);
    CHECK_EQ(receipt_file_row(&r, 5), 0);
    CHECK_EQ(receipt_file_row(&r, 6), 0); // the empty line between two blocks
    CHECK_EQ(receipt_file_row(&r, 7), 2);
    CHECK_EQ(receipt_file_row(&r, 100), 2);
    Receipt none = {0};
    CHECK_EQ(receipt_file_row(&none, 3), 0);
    arena_free(a);
}

TEST(receipt_rejects_what_is_not_one) {
    Arena *a = arena_new(0);
    Receipt r;
    Str error = S("");
    Str text = str_fmt(a, "%.*s\r\nhello\r\nworld\r\n",
                       STR_ARG(receipt_record(a, 'P', ' ', k_summary, 1, true)));
    CHECK(!receipt_read(a, text, &r, &error));
    // The first line that is not a record is the one named.
    CHECK(str_starts_with(error, S("line 2 is not a record of a receipt")));
    // 17 digits and nothing else: what follows them in memory is not read.
    CHECK(!receipt_read(a, (Str){"26011523410211165P", 17}, &r, &error));
    CHECK(!receipt_read(a, S("2601152341021116"), &r, &error));  // 16 digits only
    CHECK(!receipt_read(a, S("26011523410211165"), &r, &error)); // no type
    CHECK(!receipt_read(a, S("2601152341021116XP"), &r, &error));
    CHECK(!receipt_read(a, S("26011523410211165p"), &r, &error));
    CHECK(!receipt_read(a, S("26011523410211165@"), &r, &error));
    CHECK(!receipt_read(a, S("26011523410211165["), &r, &error));
    CHECK(!receipt_read(a, S("/6011523410211165P"), &r, &error));
    CHECK(!receipt_read(a, S(":6011523410211165P"), &r, &error));
    CHECK(receipt_read(a, S("01234567890123456A"), &r, &error));
    CHECK(receipt_read(a, S("99999999999999999Z"), &r, &error));
    CHECK(!receipt_read(a, S(""), &r, &error));
    CHECK_STR(error, S("there is no record in it"));
    CHECK(!receipt_read(a, S("\r\n   \n"), &r, &error));
    CHECK_STR(error, S("there is no record in it"));
    arena_free(a);
}

// The record with the byte at `at` replaced by `with`.
static Str splice(Arena *a, Str record, usize at, const char *with) {
    return str_fmt(a, "%.*s%s%.*s", (int)at, record.ptr, with, (int)(record.len - at - 1),
                   record.ptr + at + 1);
}

TEST(receipt_counts_characters_not_bytes) {
    Arena *a = arena_new(0);
    // A receipt decoded from Latin-1: each accented letter is two bytes, one column.
    static const char *const lines[] = {"Il file X stato trasmesso da: ok", "fine"};
    Str record = receipt_record(a, 'P', ' ', lines, 2, true);
    Str accented = splice(a, record, 160 + 1 + 8, "\xc3\xa8");
    accented = splice(a, accented, 40, "\xc3\xa0");
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, accented, &r, &error));
    CHECK_STR(r.markdown, S("```\nIl file \xc3\xa8 stato trasmesso da: ok\nfine\n```\n"));
    // Bytes that are not UTF-8 are read as U+FFFD, one character each.
    CHECK(receipt_read(a, splice(a, record, 40, "\xff"), &r, &error));
    CHECK_STR(r.markdown, S("```\nIl file X stato trasmesso da: ok\nfine\n```\n"));
    CHECK(receipt_read(a, splice(a, record, 160 + 1 + 8, "\xff"), &r, &error));
    CHECK_STR(r.markdown, S("```\nIl file \xef\xbf\xbd stato trasmesso da: ok\nfine\n```\n"));
    arena_free(a);
}

TEST(receipt_fence_is_longer_than_the_backticks_of_the_text) {
    Arena *a = arena_new(0);
    static const char *const lines[] = {"a ```` b"};
    Receipt r;
    Str error = S("");
    CHECK(receipt_read(a, receipt_record(a, 'R', ' ', lines, 1, true), &r, &error));
    CHECK_STR(r.markdown, S("`````\na ```` b\n`````\n"));
    arena_free(a);
}
