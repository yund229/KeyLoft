/* test_resp.c - RESP parser unit tests */
#include "../src/keyloft.h"
#include "tests.h"

static int parse_bytes(const char *bytes, size_t n, int *argc, char ***argv) {
    kl_buf b;
    buf_init(&b);
    buf_append(&b, bytes, n);
    int rc = resp_parse(&b, argc, argv);
    buf_free(&b);
    return rc;
}

void test_resp_parse_basic(void) {
    int argc = 0; char **argv = NULL;

    /* well-formed SET command */
    int rc = parse_bytes("*3\r\n$3\r\nSET\r\n$1\r\nk\r\n$1\r\nv\r\n",
                         36, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 3);
    if (argc == 3) {
        KL_CHECK_STR(argv[0], "SET");
        KL_CHECK_STR(argv[1], "k");
        KL_CHECK_STR(argv[2], "v");
    }
    resp_free_argv(argc, argv);
}

void test_resp_parse_inline(void) {
    int argc = 0; char **argv = NULL;

    int rc = parse_bytes("PING\r\n", 6, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 1);
    if (argc == 1) KL_CHECK_STR(argv[0], "PING");
    resp_free_argv(argc, argv);

    /* extra spaces + \r\n line ending */
    rc = parse_bytes("  SET   foo  bar \r\n", 19, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 3);
    resp_free_argv(argc, argv);

    /* blank line yields zero-arg command (dispatch skips it) */
    rc = parse_bytes("\r\n", 2, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 0);
    resp_free_argv(argc, argv);
}

void test_resp_parse_fragmented(void) {
    /* feed one byte at a time: parser must return 0 until complete */
    const char *cmd = "*2\r\n$3\r\nGET\r\n$3\r\nfoo\r\n";
    size_t total = strlen(cmd);
    kl_buf b;
    buf_init(&b);
    int saw_incomplete = 0, done = 0;
    int argc = 0; char **argv = NULL;
    int rc;
    for (size_t i = 0; i < total; i++) {
        buf_append(&b, &cmd[i], 1);
        rc = resp_parse(&b, &argc, &argv);
        if (rc == 0) saw_incomplete++;
        else if (rc == 1) { done = 1; break; }
        else KL_CHECK(rc != -1);
    }
    KL_CHECK(saw_incomplete > 0);
    KL_CHECK(done == 1);
    KL_CHECK(argc == 2);
    if (argc == 2) KL_CHECK_STR(argv[1], "foo");
    resp_free_argv(argc, argv);
    buf_free(&b);

    /* value split across two feeds */
    buf_init(&b);
    buf_append(&b, "*1\r\n$5\r\nhel", 11);
    rc = resp_parse(&b, &argc, &argv);
    KL_CHECK(rc == 0);
    buf_append(&b, "lo\r\n", 4);
    rc = resp_parse(&b, &argc, &argv);
    KL_CHECK(rc == 1);
    if (rc == 1) KL_CHECK_STR(argv[0], "hello");
    resp_free_argv(argc, argv);
    buf_free(&b);
}

void test_resp_parse_errors(void) {
    int argc = 0; char **argv = NULL;

    /* array expecting a bulk string but got a '+' marker: protocol error */
    KL_CHECK(parse_bytes("*1\r\n+bad\r\n", 10, &argc, &argv) == -1);

    /* negative multibulk count */
    KL_CHECK(parse_bytes("*-1\r\n", 5, &argc, &argv) == -1);

    /* bulk length without digits */
    KL_CHECK(parse_bytes("*1\r\n$\r\n", 7, &argc, &argv) == -1);

    /* a '+' line alone is treated as an INLINE command (redis semantics) */
    int rc = parse_bytes("+hello\r\n", 8, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 1);
    if (argc == 1) KL_CHECK_STR(argv[0], "+hello");
    resp_free_argv(argc, argv);

    /* declared length shorter than value: reads exactly $2 bytes */
    kl_buf b;
    buf_init(&b);
    buf_append(&b, "*1\r\n$2\r\nhello\r\n", 15);
    rc = resp_parse(&b, &argc, &argv);
    KL_CHECK(rc == 1);
    KL_CHECK(argc == 1);
    if (argc == 1) KL_CHECK_STR(argv[0], "he");  /* reads exactly $2 */
    resp_free_argv(argc, argv);
    buf_free(&b);
}
