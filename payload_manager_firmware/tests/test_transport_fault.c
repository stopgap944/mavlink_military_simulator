/* The bench transport-fault schedules (issue #73).
 *
 * Seam: transport_fault.h, the composition root's injection helpers — a
 * clock in, a link-present answer out; a received block, a clock and a
 * period in, a spliced block out. The core is not driven here: the
 * injection sits at the transport seam and the core stays byte-free, and
 * what the flap then does to the link-loss Inhibit record is the core
 * suites' contract, already graded through payload_manager_report_link.
 *
 * The contract readings proven here:
 * - The flap is a duty cycle over uptime: away for the first down_ms of
 *   every period, back for the rest, both edges landing inside one ms of
 *   the schedule so ordinary 100 ms ticks observe them; a down_ms at or
 *   beyond the period never lets the link back.
 * - The junk splice is one tear per period, stamped over the middle of a
 *   block that is big enough to tear; a second read inside the same period
 *   passes whole, the next period's first read splices again, and a block
 *   too short to tear stays whole and does not consume the period.
 */
#include "pm_test_helpers.h"
#include "transport_fault.h"

static void test_flap_is_a_duty_cycle_over_uptime(void)
{
    /* 5000 ms period, away for its first 1000 ms. */
    CHECK(!transport_fault_flap_present(0, 5000, 1000));
    CHECK(!transport_fault_flap_present(999, 5000, 1000));
    /* Back for the rest of the period. */
    CHECK(transport_fault_flap_present(1000, 5000, 1000));
    CHECK(transport_fault_flap_present(4999, 5000, 1000));
    /* Away again on the next period, back again after it. */
    CHECK(!transport_fault_flap_present(5000, 5000, 1000));
    CHECK(transport_fault_flap_present(9000, 5000, 1000));
}

static void test_flap_down_covering_the_period_never_recovers(void)
{
    CHECK(!transport_fault_flap_present(12345, 5000, 5000));
    CHECK(!transport_fault_flap_present(12345, 5000, 6000));
}

static void fill_untorn(uint8_t *chunk, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        chunk[i] = (uint8_t)i;
    }
}

static void test_junk_splices_once_per_period(void)
{
    uint8_t chunk[64];

    /* The first read splices: the four bytes at the middle become the
     * junk pattern, and the tear stays in the middle. */
    fill_untorn(chunk, sizeof(chunk));
    transport_fault_junk_inject(chunk, sizeof(chunk), 1500, 1000);
    CHECK(chunk[32] == 0xDE && chunk[33] == 0xAD &&
          chunk[34] == 0xBE && chunk[35] == 0xEF);
    CHECK(chunk[31] == 31 && chunk[36] == 36);

    /* A second read inside the same period passes whole. */
    fill_untorn(chunk, sizeof(chunk));
    transport_fault_junk_inject(chunk, sizeof(chunk), 1900, 1000);
    CHECK(chunk[32] == 32);

    /* The next period's first read splices again. */
    transport_fault_junk_inject(chunk, sizeof(chunk), 2100, 1000);
    CHECK(chunk[32] == 0xDE);
}

static void test_junk_passes_short_blocks_whole(void)
{
    uint8_t chunk[8];

    memset(chunk, 0x00, sizeof(chunk));
    /* A fresh period, but a block too short to tear: whole, and the
     * period is not consumed. */
    transport_fault_junk_inject(chunk, 7, 5000, 1000);
    CHECK(chunk[0] == 0x00 && chunk[3] == 0x00);

    /* Still the same period, and it was not consumed: the shortest
     * block that tears, eight bytes, is spliced at four. */
    transport_fault_junk_inject(chunk, 8, 5500, 1000);
    CHECK(chunk[4] == 0xDE && chunk[7] == 0xEF);
}

int main(void)
{
    test_flap_is_a_duty_cycle_over_uptime();
    test_flap_down_covering_the_period_never_recovers();
    test_junk_splices_once_per_period();
    test_junk_passes_short_blocks_whole();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
