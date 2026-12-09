#include <stdio.h>

#define TLB_SIZE 16

/* Same definitions as the top of vm.c */
typedef struct {
    int page_number;
    int frame_number;
    int valid;
    unsigned long long insertion_order;
} TLBEntry;

static TLBEntry tlb[TLB_SIZE];
static unsigned long long tlb_insertion_clock = 0;
static unsigned long long tlb_hits = 0;

#include "tlb.c"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); fails++; } \
} while (0)

static void reset_tlb(void)
{
    for (int i = 0; i < TLB_SIZE; i++) {
        tlb[i].valid = 0;
        tlb[i].insertion_order = 0;
    }
    tlb_insertion_clock = 0;
    tlb_hits = 0;
}

static int count_valid_for(int page)
{
    int n = 0;
    for (int i = 0; i < TLB_SIZE; i++)
        if (tlb[i].valid && tlb[i].page_number == page) n++;
    return n;
}

static int count_valid(void)
{
    int n = 0;
    for (int i = 0; i < TLB_SIZE; i++) if (tlb[i].valid) n++;
    return n;
}

int main(void)
{
    printf("--- Test 1: empty TLB ---\n");
    reset_tlb();
    CHECK(search_tlb(5) == -1, "miss on empty TLB");
    CHECK(tlb_hits == 0, "miss does not count a hit");

    printf("--- Test 2: hit returns frame and counts ---\n");
    reset_tlb();
    update_tlb(7, 42);
    CHECK(search_tlb(7) == 42, "hit returns correct frame");
    CHECK(tlb_hits == 1, "hit counted once");
    CHECK(search_tlb(8) == -1 && tlb_hits == 1, "miss afterwards leaves counter alone");

    printf("--- Test 3: fill past 16 entries, FIFO eviction ---\n");
    reset_tlb();
    for (int p = 0; p < 20; p++) update_tlb(p, 100 + p);
    CHECK(count_valid() == TLB_SIZE, "TLB holds exactly 16 valid entries");
    CHECK(search_tlb(0) == -1 && search_tlb(1) == -1 &&
          search_tlb(2) == -1 && search_tlb(3) == -1, "pages 0-3 (oldest) were evicted");
    CHECK(search_tlb(4) == 104 && search_tlb(19) == 119, "pages 4 and 19 present with correct frames");

    printf("--- Test 4: a hit does NOT change FIFO order ---\n");
    reset_tlb();
    for (int p = 0; p < TLB_SIZE; p++) update_tlb(p, p);
    search_tlb(0);                 /* page 0 is oldest; hit it repeatedly */
    search_tlb(0);
    update_tlb(100, 100);          /* must still evict page 0 */
    CHECK(search_tlb(0) == -1, "oldest page evicted even after being hit (FIFO, not LRU)");
    CHECK(search_tlb(1) == 1, "page 1 still present");

    printf("--- Test 5: invalidation and slot reuse ---\n");
    reset_tlb();
    for (int p = 0; p < TLB_SIZE; p++) update_tlb(p, p);
    invalidate_tlb(5);
    CHECK(search_tlb(5) == -1, "invalidated page misses");
    CHECK(count_valid() == TLB_SIZE - 1, "one fewer valid entry");
    update_tlb(50, 50);            /* should reuse the freed slot, evict nobody */
    CHECK(count_valid() == TLB_SIZE, "freed slot reused");
    CHECK(search_tlb(0) == 0 && search_tlb(50) == 50, "no valid entry was evicted by the reuse");
    update_tlb(51, 51);            /* full again: oldest remaining valid is page 0 */
    CHECK(search_tlb(0) == -1, "FIFO order preserved: page 0 evicted next");
    CHECK(search_tlb(1) == 1, "page 1 still present");
    update_tlb(52, 52);            /* now page 1 is the oldest */
    CHECK(search_tlb(1) == -1, "then page 1 evicted (order among old entries intact)");

    printf("--- Test 6: no duplicate mappings ---\n");
    reset_tlb();
    update_tlb(9, 1);
    update_tlb(9, 2);
    update_tlb(9, 3);
    CHECK(count_valid_for(9) == 1, "only one valid entry for page 9");
    CHECK(search_tlb(9) == 3, "frame updated in place to latest value");
    CHECK(count_valid() == 1, "re-inserting did not use extra slots");

    printf("--- Test 7: in-place update does not refresh FIFO order ---\n");
    reset_tlb();
    for (int p = 0; p < TLB_SIZE; p++) update_tlb(p, p);
    update_tlb(0, 999);            /* page 0 is oldest; remap it */
    update_tlb(200, 200);          /* page 0 should still be the one evicted */
    CHECK(search_tlb(0) == -1, "remapped oldest page still evicted first");

    printf("--- Test 8: invalidate edge cases ---\n");
    reset_tlb();
    update_tlb(3, 3);
    invalidate_tlb(200);           /* page not in TLB */
    CHECK(search_tlb(3) == 3, "invalidating an absent page changes nothing");
    invalidate_tlb(3);
    invalidate_tlb(3);             /* twice is harmless */
    CHECK(search_tlb(3) == -1, "double invalidate is harmless");

    printf("\n%s (%d failure%s)\n",
           fails ? "SOME TESTS FAILED" : "ALL TESTS PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}