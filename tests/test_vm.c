/*
 * Internal-state tests for vm.c: LRU replacement, eviction, and
 * TLB/page-table consistency (README Section 9, additional tests 4-7).
 * Build and run from the project root:
 *   gcc -Wall -Wextra -std=c11 -Wno-unused-function tests/test_vm.c -o test_vm && ./test_vm
 * Optional argument: path to BACKING_STORE.bin (default: BACKING_STORE.bin)
 */
#define _POSIX_C_SOURCE 200809L   /* for dup, dup2, fileno */
#include <fcntl.h>
#include <unistd.h>

#define VM_NO_MAIN
#include "../vm.c"

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); fails++; } \
} while (0)

/* Translate the first byte of a page with translate_address()'s output
 * line silenced, so only test results are printed. */
static void access_page(int page)
{
    fflush(stdout);
    int saved = dup(fileno(stdout));
    int null_fd = open("/dev/null", O_WRONLY);
    dup2(null_fd, fileno(stdout));

    translate_address(page * PAGE_SIZE);

    fflush(stdout);
    dup2(saved, fileno(stdout));
    close(null_fd);
    close(saved);
}

static void reset(void)
{
    initialize_memory();
}

/* Every valid TLB entry must map a resident page to its real frame. */
static int tlb_consistent(void)
{
    for (int i = 0; i < TLB_SIZE; i++) {
        if (!tlb[i].valid) continue;
        int p = tlb[i].page_number;
        if (!page_table[p].valid || page_table[p].frame_number != tlb[i].frame_number)
            return 0;
    }
    return 1;
}

static int tlb_has_valid(int page)
{
    for (int i = 0; i < TLB_SIZE; i++)
        if (tlb[i].valid && tlb[i].page_number == page) return 1;
    return 0;
}

/* Compare the byte in physical memory with the same byte in the backing store. */
static int byte_matches_backing_store(int page)
{
    int8_t expected;
    if (fseek(backing_store, (long)page * PAGE_SIZE, SEEK_SET) != 0) return 0;
    if (fread(&expected, 1, 1, backing_store) != 1) return 0;
    int frame = page_table[page].frame_number;
    return page_table[page].valid && physical_memory[frame * PAGE_SIZE] == expected;
}

int main(int argc, char *argv[])
{
    const char *store_path = (argc > 1) ? argv[1] : "BACKING_STORE.bin";
    backing_store = fopen(store_path, "rb");
    if (backing_store == NULL) {
        perror("Error opening backing store");
        return 1;
    }

    printf("--- Test 4: recently used page accessed before memory is full ---\n");
    reset();
    access_page(0);
    access_page(1);
    access_page(2);
    access_page(0);                              /* page 0 used again */
    CHECK(page_faults == 3, "only the 3 first accesses fault");
    CHECK(last_access[0] > last_access[2], "page 0 is now the most recently used");
    CHECK(next_free_frame == 3, "no replacement while free frames remain");

    printf("--- Test 5: previously evicted page is accessed again ---\n");
    reset();
    for (int p = 0; p < NUM_FRAMES; p++) access_page(p);   /* fill all 64 frames */
    access_page(NUM_FRAMES);                     /* page 64 evicts page 0 (LRU) */
    CHECK(!page_table[0].valid, "page 0 was evicted");
    unsigned long long faults_before = page_faults;
    access_page(0);                              /* bring page 0 back */
    CHECK(page_faults == faults_before + 1, "re-accessing the evicted page is a page fault");
    CHECK(page_table[0].valid, "page 0 is resident again");
    CHECK(byte_matches_backing_store(0), "reloaded page holds the correct data");

    printf("--- Test 6: a TLB hit updates LRU information ---\n");
    reset();
    for (int p = 0; p < TLB_SIZE; p++) access_page(p);    /* pages 0-15 fill the TLB */
    unsigned long long hits_before = tlb_hits;
    access_page(0);                              /* page 0 is still in the TLB */
    CHECK(tlb_hits == hits_before + 1, "page 0 access was a TLB hit");
    for (int p = TLB_SIZE; p < NUM_FRAMES; p++) access_page(p);   /* fill memory */
    access_page(NUM_FRAMES);                     /* forces one LRU eviction */
    CHECK(page_table[0].valid, "page 0 kept (its TLB hit made it recently used)");
    CHECK(!page_table[1].valid, "page 1 evicted (least recently used)");

    printf("--- Test 7: an evicted page has no valid TLB mapping ---\n");
    reset();
    for (int p = 0; p < NUM_FRAMES; p++) access_page(p);
    update_tlb(0, page_table[0].frame_number);  /* put the LRU page in the TLB */
    CHECK(tlb_has_valid(0), "page 0 is in the TLB before eviction");
    access_page(NUM_FRAMES);                     /* evicts page 0 */
    CHECK(!page_table[0].valid, "page 0 evicted from the page table");
    CHECK(!tlb_has_valid(0), "page 0 has no valid TLB entry after eviction");
    CHECK(tlb_consistent(), "every valid TLB entry maps a resident page");

    printf("--- LRU evicts least recently used, not oldest loaded ---\n");
    reset();
    for (int p = 0; p < NUM_FRAMES; p++) access_page(p);   /* memory full */
    int frame_of_page1 = page_table[1].frame_number;
    access_page(0);                              /* oldest-loaded page used again */
    access_page(NUM_FRAMES);                     /* new page needs a frame */
    CHECK(page_table[0].valid, "page 0 kept: LRU, not FIFO");
    CHECK(!page_table[1].valid, "page 1 evicted as least recently used");
    CHECK(page_table[NUM_FRAMES].frame_number == frame_of_page1,
          "new page took the evicted page's frame");
    CHECK(frame_to_page[frame_of_page1] == NUM_FRAMES, "frame-to-page map updated");

    fclose(backing_store);
    printf("\n%s (%d failure%s)\n",
           fails ? "SOME TESTS FAILED" : "ALL TESTS PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
