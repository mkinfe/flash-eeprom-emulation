/* Unit tests: API behaviour, page swap, page ring, persistence and recovery from damaged flash. */
#include <string.h>

#include "ee/eeprom_emul.h"
#include "sim_flash.h"
#include "test_util.h"

#define PAGE   2048u
#define BASE   0x08000000u
#define PAGES  12u

static uint8_t g_mem[PAGES * PAGE];
static sim_flash_t g_sim;
static ee_config_t g_cfg;
static ee_t g_ee;

/* Two pages configured the pre-ring way (page_count left at 0): checks compatibility. */
static void setup(void)
{
    sim_flash_init(&g_sim, g_mem, BASE, sizeof g_mem, PAGE, 1u);
    (void)memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.flash = sim_flash_ops(&g_sim);
    g_cfg.page_addr[0] = BASE;
    g_cfg.page_addr[1] = BASE + PAGE;
    g_cfg.page_size = PAGE;
    CHECK(ee_init(&g_ee, &g_cfg) == EE_OK);
}

/* A ring of n pages; descending = ring order opposite to the address order. */
static void setup_ring(uint32_t n, int descending)
{
    sim_flash_init(&g_sim, g_mem, BASE, sizeof g_mem, PAGE, 1u);
    (void)memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.flash = sim_flash_ops(&g_sim);
    for (uint32_t i = 0u; i < n; i++) {
        g_cfg.page_addr[i] = BASE + (descending ? (n - 1u - i) : i) * PAGE;
    }
    g_cfg.page_size = PAGE;
    g_cfg.page_count = n;
    CHECK(ee_init(&g_ee, &g_cfg) == EE_OK);
}

static void reboot(void)
{
    CHECK(ee_init(&g_ee, &g_cfg) == EE_OK);
}

static void fill(uint8_t *buf, uint16_t len, uint8_t seed)
{
    for (uint16_t i = 0u; i < len; i++) {
        buf[i] = (uint8_t)(seed + (uint8_t)(i * 7u));
    }
}

static int value_is(uint16_t id, const uint8_t *expected, uint16_t len)
{
    uint8_t buf[EE_MAX_DATA];
    uint16_t out = 0u;

    return (ee_read(&g_ee, id, buf, sizeof buf, &out) == EE_OK) && (out == len) && (memcmp(buf, expected, len) == 0);
}

static void test_blank_flash_is_formatted(void)
{
    setup();
    CHECK(g_ee.generation == 1u);
    CHECK(g_ee.key_count == 0u);
    CHECK(ee_free_space(&g_ee) == PAGE - 16u);
    CHECK(g_sim.erases[0] == 0u); /* blank pages are not erased again */
}

static void test_write_then_read(void)
{
    const uint8_t v[5] = { 1, 2, 3, 4, 5 };

    setup();
    CHECK(ee_write(&g_ee, 10u, v, sizeof v) == EE_OK);
    CHECK(value_is(10u, v, sizeof v));
}

static void test_overwrite_returns_latest(void)
{
    uint8_t a[20];
    uint8_t b[3];

    setup();
    fill(a, sizeof a, 1u);
    fill(b, sizeof b, 9u);
    CHECK(ee_write(&g_ee, 1u, a, sizeof a) == EE_OK);
    CHECK(ee_write(&g_ee, 1u, b, sizeof b) == EE_OK);
    CHECK(value_is(1u, b, sizeof b));
}

static void test_unchanged_value_not_written(void)
{
    const uint8_t v[8] = { 7, 7, 7, 7, 7, 7, 7, 7 };

    setup();
    CHECK(ee_write(&g_ee, 3u, v, sizeof v) == EE_OK);
    CHECK(ee_write(&g_ee, 3u, v, sizeof v) == EE_OK);
    CHECK(g_ee.stats.records_written == 1u);
    CHECK(g_ee.stats.writes_skipped == 1u);
}

static void test_parameter_errors(void)
{
    uint8_t buf[4] = { 0 };
    const uint8_t big[EE_MAX_DATA + 1u] = { 0 };
    ee_t fresh;

    setup();
    (void)memset(&fresh, 0, sizeof fresh);
    CHECK(ee_write(&fresh, 1u, buf, 1u) == EE_ERR_NOT_INIT);
    CHECK(ee_write(&g_ee, EE_ID_INVALID, buf, 1u) == EE_ERR_PARAM);
    CHECK(ee_write(&g_ee, 1u, NULL, 1u) == EE_ERR_PARAM);
    CHECK(ee_write(&g_ee, 1u, buf, 0u) == EE_ERR_PARAM);
    CHECK(ee_write(&g_ee, 1u, big, (uint16_t)sizeof big) == EE_ERR_PARAM);
    CHECK(ee_read(&g_ee, 1u, buf, sizeof buf, NULL) == EE_ERR_NOT_FOUND);
    CHECK(ee_delete(&g_ee, 1u) == EE_ERR_NOT_FOUND);
}

static void test_buffer_too_small_leaves_buffer_untouched(void)
{
    const uint8_t v[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    uint8_t buf[4] = { 0xAA, 0xAA, 0xAA, 0xAA };
    uint16_t len = 0u;

    setup();
    CHECK(ee_write(&g_ee, 2u, v, sizeof v) == EE_OK);
    CHECK(ee_read(&g_ee, 2u, buf, sizeof buf, &len) == EE_ERR_BUFFER_SMALL);
    CHECK(len == sizeof v);
    CHECK(buf[0] == 0xAAu);
}

static void test_delete(void)
{
    const uint8_t v[4] = { 4, 3, 2, 1 };
    uint8_t buf[4];

    setup();
    CHECK(ee_write(&g_ee, 5u, v, sizeof v) == EE_OK);
    CHECK(ee_delete(&g_ee, 5u) == EE_OK);
    CHECK(ee_read(&g_ee, 5u, buf, sizeof buf, NULL) == EE_ERR_NOT_FOUND);
    reboot();
    CHECK(ee_read(&g_ee, 5u, buf, sizeof buf, NULL) == EE_ERR_NOT_FOUND);
}

static void test_values_survive_reboot(void)
{
    uint8_t v[3][40];

    setup();
    for (uint8_t i = 0u; i < 3u; i++) {
        fill(v[i], sizeof v[i], (uint8_t)(i * 50u));
        CHECK(ee_write(&g_ee, (uint16_t)(100u + i), v[i], sizeof v[i]) == EE_OK);
    }
    reboot();
    for (uint8_t i = 0u; i < 3u; i++) {
        CHECK(value_is((uint16_t)(100u + i), v[i], sizeof v[i]));
    }
}

static void test_page_swap_keeps_latest_values(void)
{
    uint8_t keep[30];
    uint8_t v[64];

    setup();
    fill(keep, sizeof keep, 3u);
    CHECK(ee_write(&g_ee, 1u, keep, sizeof keep) == EE_OK);
    for (uint16_t n = 0u; n < 200u; n++) {
        fill(v, sizeof v, (uint8_t)n);
        CHECK(ee_write(&g_ee, 2u, v, sizeof v) == EE_OK);
    }
    CHECK(g_ee.stats.gc_runs >= 5u);
    CHECK(value_is(1u, keep, sizeof keep));
    CHECK(value_is(2u, v, sizeof v));
    reboot(); /* both pages are valid now: the newer generation must win */
    CHECK(value_is(1u, keep, sizeof keep));
    CHECK(value_is(2u, v, sizeof v));
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_keys_full(void)
{
    const uint8_t v[1] = { 1 };

    setup();
    for (uint16_t id = 0u; id < EE_MAX_KEYS; id++) {
        CHECK(ee_write(&g_ee, id, v, sizeof v) == EE_OK);
    }
    CHECK(ee_write(&g_ee, (uint16_t)EE_MAX_KEYS, v, sizeof v) == EE_ERR_KEYS_FULL);
    CHECK(ee_delete(&g_ee, 0u) == EE_OK);
    CHECK(ee_write(&g_ee, (uint16_t)EE_MAX_KEYS, v, sizeof v) == EE_OK);
}

static void test_page_full_keeps_old_values(void)
{
    uint8_t v[EE_MAX_DATA];
    uint16_t id = 0u;
    ee_status_t st = EE_OK;

    setup();
    fill(v, sizeof v, 0x55u);
    while ((st == EE_OK) && (id < 20u)) {
        st = ee_write(&g_ee, id, v, sizeof v);
        id++;
    }
    CHECK(st == EE_ERR_FULL);
    for (uint16_t i = 0u; i + 1u < id; i++) {
        CHECK(value_is(i, v, sizeof v));
    }
    reboot();
    CHECK(value_is(0u, v, sizeof v));
}

static void test_interrupted_commit_keeps_old_value(void)
{
    const uint8_t v_old[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
    const uint8_t v_new[8] = { 2, 2, 2, 2, 2, 2, 2, 2 };

    setup();
    CHECK(ee_write(&g_ee, 1u, v_old, sizeof v_old) == EE_OK);
    sim_flash_arm_cut(&g_sim, 2); /* header and data unit complete, commit unit interrupted */
    CHECK(ee_write(&g_ee, 1u, v_new, sizeof v_new) != EE_OK);
    CHECK(g_sim.power_lost);
    sim_flash_power_restore(&g_sim);
    reboot();
    CHECK(value_is(1u, v_old, sizeof v_old));
    CHECK(!g_ee.needs_gc); /* the uncommitted record is skipped, the log continues after it */
    CHECK(ee_write(&g_ee, 1u, v_new, sizeof v_new) == EE_OK);
    CHECK(value_is(1u, v_new, sizeof v_new));
    reboot();
    CHECK(value_is(1u, v_new, sizeof v_new));
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_damaged_tail_forces_page_swap(void)
{
    const uint8_t v[16] = { 9 };
    const uint8_t w[16] = { 8 };
    uint32_t off;

    setup();
    CHECK(ee_write(&g_ee, 1u, v, sizeof v) == EE_OK);
    off = g_ee.write_offset;
    /* An interrupted header write: some bits cleared, header CRC wrong. */
    g_mem[(g_ee.cfg.page_addr[g_ee.active] - BASE) + off] = 0x12u;
    g_mem[(g_ee.cfg.page_addr[g_ee.active] - BASE) + off + 3u] = 0x00u;
    reboot();
    CHECK(g_ee.needs_gc);
    CHECK(value_is(1u, v, sizeof v));
    CHECK(ee_write(&g_ee, 2u, w, sizeof w) == EE_OK);
    CHECK(g_ee.stats.gc_runs == 1u);
    CHECK(value_is(1u, v, sizeof v) && value_is(2u, w, sizeof w));
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_corrupted_value_reports_crc_error(void)
{
    const uint8_t v[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t buf[8];

    setup();
    CHECK(ee_write(&g_ee, 1u, v, sizeof v) == EE_OK);
    g_mem[(g_ee.cfg.page_addr[g_ee.active] - BASE) + g_ee.index[0].offset + EE_UNIT_SIZE] = 0x7Fu; /* bit flip */
    CHECK(ee_read(&g_ee, 1u, buf, sizeof buf, NULL) == EE_ERR_CRC);
}

static void test_bad_configuration(void)
{
    ee_config_t bad;

    setup();
    bad = g_cfg;
    bad.page_size = 100u; /* not a multiple of the unit, too small */
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad = g_cfg;
    bad.page_addr[1] = BASE + 8u; /* overlapping pages */
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad = g_cfg;
    bad.flash.erase_page = NULL;
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad = g_cfg;
    bad.page_count = 1u; /* a ring needs at least two pages */
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad = g_cfg;
    bad.page_count = EE_MAX_PAGES + 1u;
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad = g_cfg;
    bad.page_count = 4u;
    bad.page_addr[2] = BASE + 2u * PAGE;
    bad.page_addr[3] = BASE + 2u * PAGE + 8u; /* overlaps page 2 */
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
    bad.page_addr[3] = BASE + 5u * PAGE + 4u; /* not unit aligned */
    CHECK(ee_init(&g_ee, &bad) == EE_ERR_PARAM);
}

/* Writes that cause `swaps` page swaps; id 1 never changes, id 2 always does. */
static void churn(uint32_t swaps, uint8_t *last, uint16_t len)
{
    uint8_t n = 0u;

    while (g_ee.stats.gc_runs < swaps) {
        fill(last, len, n++);
        CHECK(ee_write(&g_ee, 2u, last, len) == EE_OK);
    }
}

static void test_ring_spreads_erases_evenly(void)
{
    const uint32_t n = 10u;
    uint8_t keep[24];
    uint8_t v[48];
    uint32_t lo = 0xFFFFFFFFu;
    uint32_t hi = 0u;

    setup_ring(n, 0);
    fill(keep, sizeof keep, 0x31u);
    CHECK(ee_write(&g_ee, 1u, keep, sizeof keep) == EE_OK);
    churn(5u * n, v, sizeof v); /* five full turns of the ring */
    for (uint32_t p = 0u; p < n; p++) {
        lo = (g_sim.erases[p] < lo) ? g_sim.erases[p] : lo;
        hi = (g_sim.erases[p] > hi) ? g_sim.erases[p] : hi;
    }
    CHECK(lo >= 4u);       /* every page took its share ... */
    CHECK((hi - lo) <= 1u); /* ... and no page more than one erase ahead */
    CHECK(g_sim.erases[n] == 0u); /* pages outside the ring are never touched */
    CHECK(g_ee.active == (uint8_t)(g_ee.stats.gc_runs % n));
    reboot(); /* many pages are valid now: the highest generation must win */
    CHECK(value_is(1u, keep, sizeof keep));
    CHECK(value_is(2u, v, sizeof v));
    CHECK(g_ee.active == (uint8_t)((5u * n) % n));
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_ring_order_is_the_array_order(void)
{
    uint8_t v[48];

    setup_ring(6u, 1); /* page_addr[] in descending address order */
    churn(14u, v, sizeof v);
    reboot();
    CHECK(value_is(2u, v, sizeof v));
    CHECK(g_ee.active == (uint8_t)(14u % 6u));
    CHECK(g_cfg.page_addr[g_ee.active] == BASE + (6u - 1u - 2u) * PAGE);
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_two_page_data_mounts_in_a_larger_ring(void)
{
    uint8_t keep[16];
    uint8_t v[48];

    setup(); /* written by the two-page configuration */
    fill(keep, sizeof keep, 0x44u);
    CHECK(ee_write(&g_ee, 1u, keep, sizeof keep) == EE_OK);
    churn(3u, v, sizeof v);
    for (uint32_t i = 2u; i < 8u; i++) {
        g_cfg.page_addr[i] = BASE + i * PAGE;
    }
    g_cfg.page_count = 8u; /* same first two pages, six more added */
    reboot();
    CHECK(value_is(1u, keep, sizeof keep));
    CHECK(value_is(2u, v, sizeof v));
    churn(g_ee.stats.gc_runs + 8u, v, sizeof v); /* new pages join the ring */
    CHECK(g_sim.erases[7] == 0u); /* page 7 was blank: used without an erase */
    reboot();
    CHECK(value_is(1u, keep, sizeof keep));
    CHECK(value_is(2u, v, sizeof v));
    CHECK(g_sim.write_once_violations == 0u);
}

static void test_power_cut_in_ring_swap_keeps_values(void)
{
    uint8_t keep[16];
    uint8_t v[48];
    uint8_t w[48];
    uint32_t cuts = 0u;

    setup_ring(4u, 0);
    fill(keep, sizeof keep, 0x55u);
    CHECK(ee_write(&g_ee, 1u, keep, sizeof keep) == EE_OK);
    churn(6u, v, sizeof v); /* the ring wrapped: the next target page holds old valid data */
    for (uint32_t ops = 0u; ops < 24u; ops++) {
        uint8_t seed = (uint8_t)(ops * 9u);
        while (ee_free_space(&g_ee) >= (16u + sizeof w)) {
            fill(v, sizeof v, seed++);
            CHECK(ee_write(&g_ee, 2u, v, sizeof v) == EE_OK); /* fill the page: the next write must swap */
        }
        fill(w, sizeof w, (uint8_t)(seed + 100u));
        sim_flash_arm_cut(&g_sim, (int32_t)ops); /* cut at step `ops` of the swap: erase, copies, VALID */
        (void)ee_write(&g_ee, 2u, w, sizeof w);
        cuts += g_sim.power_lost ? 1u : 0u;
        sim_flash_power_restore(&g_sim);
        reboot();
        CHECK(value_is(1u, keep, sizeof keep));
        CHECK(value_is(2u, v, sizeof v) || value_is(2u, w, sizeof w));
        if (value_is(2u, w, sizeof w)) {
            (void)memcpy(v, w, sizeof v);
        }
    }
    CHECK(cuts > 10u);
    CHECK(g_sim.write_once_violations == 0u);
}

int main(void)
{
    RUN(test_blank_flash_is_formatted);
    RUN(test_write_then_read);
    RUN(test_overwrite_returns_latest);
    RUN(test_unchanged_value_not_written);
    RUN(test_parameter_errors);
    RUN(test_buffer_too_small_leaves_buffer_untouched);
    RUN(test_delete);
    RUN(test_values_survive_reboot);
    RUN(test_page_swap_keeps_latest_values);
    RUN(test_keys_full);
    RUN(test_page_full_keeps_old_values);
    RUN(test_interrupted_commit_keeps_old_value);
    RUN(test_damaged_tail_forces_page_swap);
    RUN(test_corrupted_value_reports_crc_error);
    RUN(test_bad_configuration);
    RUN(test_ring_spreads_erases_evenly);
    RUN(test_ring_order_is_the_array_order);
    RUN(test_two_page_data_mounts_in_a_larger_ring);
    RUN(test_power_cut_in_ring_swap_keeps_values);
    (void)printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
