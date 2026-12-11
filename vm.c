/*
 * CS3600 - Virtual Memory Manager
 * Physical memory: 64 frames; TLB: 16 entries
 * TLB replacement: FIFO; physical page replacement: LRU
 *
 * Team Name: SAND
 *
 * Translates 16-bit logical addresses to physical addresses using a
 * FIFO TLB, a page table, demand paging from BACKING_STORE.bin, and
 * LRU page replacement, then prints performance statistics.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <limits.h>

#define PAGE_SIZE 256
#define NUM_PAGES 256
#define NUM_FRAMES 64
#define TLB_SIZE 16
#define PHYSICAL_MEMORY_SIZE (NUM_FRAMES * PAGE_SIZE)

typedef struct {
    int frame_number;
    int valid;
} PageTableEntry;

typedef struct {
    int page_number;
    int frame_number;
    int valid;
    unsigned long long insertion_order; /* For FIFO among valid entries */
} TLBEntry;

static PageTableEntry page_table[NUM_PAGES];
static TLBEntry tlb[TLB_SIZE];
static int8_t physical_memory[PHYSICAL_MEMORY_SIZE];
static int frame_to_page[NUM_FRAMES]; /* -1 means unused */

/* LRU: update last_access[page] on EVERY reference, even a TLB hit. */
static unsigned long long last_access[NUM_PAGES];
static unsigned long long access_clock = 0;

/* TLB FIFO: insertion order, not most recent lookup. */
static unsigned long long tlb_insertion_clock = 0;
static int next_free_frame = 0;

static unsigned long long total_addresses = 0;
static unsigned long long page_faults = 0;
static unsigned long long tlb_hits = 0;
static FILE *backing_store = NULL;

static void initialize_memory(void);
static int get_page_number(int logical_address);
static int get_offset(int logical_address);
static int search_tlb(int page_number);
static void update_tlb(int page_number, int frame_number);
static void invalidate_tlb(int page_number);
static int search_page_table(int page_number);
static void load_page(int page_number, int frame_number);
static void update_lru(int page_number);
static int lru_page_replacement(void);
static int handle_page_fault(int page_number);
static int translate_address(int logical_address);
static void print_statistics(void);

static void initialize_memory(void)
{
    /* Initialize all page-table entries, TLB entries,
     * frame_to_page, last_access, clocks, and counters.
     */

    /* Page table and LRU info: no page is resident yet */
    for (int page = 0; page < NUM_PAGES; page++) {
        page_table[page].frame_number = -1;
        page_table[page].valid = 0;
        last_access[page] = 0;
    }

    /* TLB: every entry starts invalid */
    for (int i = 0; i < TLB_SIZE; i++) {
        tlb[i].page_number = -1;
        tlb[i].frame_number = -1;
        tlb[i].valid = 0;
        tlb[i].insertion_order = 0;
    }

    /* Frames: none allocated (-1 means unused) */
    for (int frame = 0; frame < NUM_FRAMES; frame++) {
        frame_to_page[frame] = -1;
    }

    /* Physical memory starts empty */
    memset(physical_memory, 0, sizeof(physical_memory));

    /* Clocks and counters */
    access_clock = 0;
    tlb_insertion_clock = 0;
    next_free_frame = 0;
    total_addresses = 0;
    page_faults = 0;
    tlb_hits = 0;
}

static int get_page_number(int logical_address)
{
    /* Extract the upper eight bits. */
    return (logical_address >> 8) & 0xFF;
}

static int get_offset(int logical_address)
{
    /* Extract the lower eight bits. */
    return logical_address & 0xFF;
}

static int search_tlb(int page_number)
{
    /* Return the frame on a valid hit; otherwise -1.
     * A hit does not touch insertion_order, so FIFO order is unchanged.
     * TLB hits are counted in translate_address().
     */
    for (int i = 0; i < TLB_SIZE; i++) {
        if (tlb[i].valid && tlb[i].page_number == page_number) {
            return tlb[i].frame_number;
        }
    }
    return -1;
}

static void update_tlb(int page_number, int frame_number)
{
    int slot = -1;

    /* Page already mapped: update its frame in place. This avoids duplicate
     * valid entries and leaves insertion_order (FIFO position) alone. */
    for (int i = 0; i < TLB_SIZE; i++) {
        if (tlb[i].valid && tlb[i].page_number == page_number) {
            tlb[i].frame_number = frame_number;
            return;
        }
    }

    /* Reuse an invalid slot if there is one */
    for (int i = 0; i < TLB_SIZE; i++) {
        if (!tlb[i].valid) {
            slot = i;
            break;
        }
    }

    /* TLB full: replace the valid entry with the oldest insertion_order. */
    if (slot == -1) {
        slot = 0;
        for (int i = 1; i < TLB_SIZE; i++) {
            if (tlb[i].insertion_order < tlb[slot].insertion_order) {
                slot = i;
            }
        }
    }

    tlb[slot].page_number = page_number;
    tlb[slot].frame_number = frame_number;
    tlb[slot].valid = 1;
    tlb[slot].insertion_order = tlb_insertion_clock++;  /* only on insertion */
}

static void invalidate_tlb(int page_number)
{
    /* Invalidate ALL entries mapping the evicted page. */
    for (int i = 0; i < TLB_SIZE; i++) {
        if (tlb[i].valid && tlb[i].page_number == page_number) {
            tlb[i].valid = 0;
        }
    }
}

static int search_page_table(int page_number)
{
    /* Return resident frame, or -1 if page is absent. */

    /* Guard against an out-of-range page number */
    if (page_number < 0 || page_number >= NUM_PAGES) {
        return -1;
    }

    /* Page is resident: return the frame it lives in */
    if (page_table[page_number].valid) {
        return page_table[page_number].frame_number;
    }

    return -1;   /* page not in memory: caller must handle the page fault */
}

static void load_page(int page_number, int frame_number)
{
    /* Seek to page_number * PAGE_SIZE in backing_store,
     * then read exactly PAGE_SIZE bytes into physical_memory
     * starting at frame_number * PAGE_SIZE. Check for errors.
     */
    long offset = (long)page_number * PAGE_SIZE;

    /* 1. Seek to the start of the page in the backing store */
    if (fseek(backing_store, offset, SEEK_SET) != 0) {
        perror("Error seeking in backing store");
        exit(EXIT_FAILURE);
    }

    /* 2. Read exactly PAGE_SIZE bytes into the chosen frame */
    size_t bytes_read = fread(&physical_memory[frame_number * PAGE_SIZE],
                              1, PAGE_SIZE, backing_store);

    /* 3. Report a read error or a short read */
    if (bytes_read != PAGE_SIZE) {
        if (ferror(backing_store)) {
            perror("Error reading backing store");
        } else {
            fprintf(stderr,
                    "Error: short read for page %d (got %zu of %d bytes)\n",
                    page_number, bytes_read, PAGE_SIZE);
        }
        exit(EXIT_FAILURE);
    }
}

static void update_lru(int page_number)
{
    /* Increment access_clock and record this page's
     * latest reference in last_access[page_number].
     * Called once for EVERY logical address, including TLB hits.
     */
    access_clock++;
    last_access[page_number] = access_clock;
}

static int lru_page_replacement(void)
{
    /* Only called when all 64 frames are occupied.
     * 1. Find resident page with smallest last_access value.
     * 2. Invalidate its page-table entry and all TLB mappings.
     * 3. Return its frame for reuse.
     * Do not choose the oldest-loaded page (that would be FIFO).
     */
    int victim_page = -1;
    unsigned long long oldest = ULLONG_MAX;   /* same type as last_access */

    /* 1. Find the resident page with the smallest last_access value */
    for (int page = 0; page < NUM_PAGES; page++) {
        if (page_table[page].valid && last_access[page] < oldest) {
            oldest = last_access[page];
            victim_page = page;
        }
    }

    if (victim_page == -1) {
        return -1;   /* no resident page found: should never happen when all 64 frames are full */
    }

    /* Remember the frame before invalidating the entry */
    int victim_frame = page_table[victim_page].frame_number;

    /* 2. Invalidate the page-table entry and every TLB mapping for it */
    page_table[victim_page].valid = 0;
    invalidate_tlb(victim_page);

    /* 3. Return the freed frame for reuse */
    return victim_frame;
}

static int handle_page_fault(int page_number)
{
    /*
     * 1. Increment page_faults.
     * 2. Use next_free_frame while free frames remain;
     *    otherwise call lru_page_replacement().
     * 3. Load the page from backing_store.
     * 4. Update page_table and frame_to_page.
     * 5. Return selected frame number.
     */
    int frame;

    /* 1. Count the page fault */
    page_faults++;

    /* 2. Use a free frame if one is left, otherwise evict the LRU page */
    if (next_free_frame < NUM_FRAMES) {
        frame = next_free_frame++;
    } else {
        frame = lru_page_replacement();
        if (frame < 0 || frame >= NUM_FRAMES) {
            fprintf(stderr, "Error: page replacement returned no frame\n");
            exit(EXIT_FAILURE);
        }
        frame_to_page[frame] = -1;   /* victim's page table + TLB entries already invalidated */
    }

    /* 3. Load the page from the backing store into the frame */
    load_page(page_number, frame);

    /* 4. Update the page table and the frame-to-page map */
    page_table[page_number].frame_number = frame;
    page_table[page_number].valid = 1;
    frame_to_page[frame] = page_number;

    /* Make sure the TLB has the new mapping before translation finishes */
    update_tlb(page_number, frame);

    /* 5. Return the selected frame */
    return frame;
}

static int translate_address(int logical_address)
{
    /*
     * 1. Extract page number and offset.
     * 2. Search TLB. Count a hit only for a valid TLB match.
     * 3. On a miss, check page table, then handle page fault
     *    if absent. Insert resolved mapping into TLB.
     * 4. Update LRU ONCE for this reference, regardless of
     *    whether the translation was a TLB hit or page fault.
     * 5. Compute physical address, read signed 8-bit value.
     * 6. Print exactly:
     *    Logical Address: N, Physical Address: N, Value: N
     * 7. Return physical address.
     */
    int page_number = get_page_number(logical_address);
    int offset = get_offset(logical_address);

    /* 2. TLB lookup: a hit counts only for a valid match */
    int frame_number = search_tlb(page_number);
    if (frame_number != -1) {
        tlb_hits++;
    } else {
        /* 3. TLB miss: page may still be resident */
        frame_number = search_page_table(page_number);
        if (frame_number != -1) {
            update_tlb(page_number, frame_number);
        } else {
            /* Page fault: handle_page_fault() also updates the TLB */
            frame_number = handle_page_fault(page_number);
        }
    }

    /* Never index physical memory with an unresolved frame */
    if (frame_number < 0) {
        fprintf(stderr, "Error: could not resolve a frame for page %d\n",
                page_number);
        exit(EXIT_FAILURE);
    }

    /* 4. Exactly one LRU update per reference, on every path */
    update_lru(page_number);

    /* 5. Physical address and signed byte */
    int physical_address = frame_number * PAGE_SIZE + offset;
    int8_t value = physical_memory[physical_address];

    /* 6. Output line */
    printf("Logical Address: %d, Physical Address: %d, Value: %d\n",
           logical_address, physical_address, value);

    /* 7. Return physical address */
    return physical_address;
}

static void print_statistics(void)
{
    /* Print total_addresses, page_faults, page-fault
     * rate, tlb_hits, and TLB-hit rate. Use two decimals for
     * percentages and handle zero addresses safely.
     */
    double page_fault_rate = 0.0;
    double tlb_hit_rate = 0.0;

    if (total_addresses > 0) {
        page_fault_rate = ((double)page_faults / total_addresses) * 100.0;
        tlb_hit_rate    = ((double)tlb_hits    / total_addresses) * 100.0;
    }

    printf("\n========== Performance Statistics ==========\n\n");
    printf("Total Addresses: %llu\n", total_addresses);
    printf("Page Faults: %llu\n", page_faults);
    printf("Page Fault Rate: %.2f%%\n", page_fault_rate);
    printf("TLB Hits: %llu\n", tlb_hits);
    printf("TLB Hit Rate: %.2f%%\n", tlb_hit_rate);
    printf("\n============================================\n");
}

/* Tests define VM_NO_MAIN before including this file so they can
 * call the functions above without a second main(). */
#ifndef VM_NO_MAIN
int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s BACKING_STORE.bin addresses.txt\n", argv[0]);
        return EXIT_FAILURE;
    }

    backing_store = fopen(argv[1], "rb");
    if (backing_store == NULL) {
        perror("Error opening backing store");
        return EXIT_FAILURE;
    }

    FILE *address_file = fopen(argv[2], "r");
    if (address_file == NULL) {
        perror("Error opening address file");
        fclose(backing_store);
        return EXIT_FAILURE;
    }

    initialize_memory();
    int logical_address;
    while (fscanf(address_file, "%d", &logical_address) == 1) {
        if (logical_address < 0 || logical_address > 65535) {
            fprintf(stderr, "Invalid logical address: %d\n", logical_address);
            fclose(address_file);
            fclose(backing_store);
            return EXIT_FAILURE;
        }
        total_addresses++;
        translate_address(logical_address);
    }

    if (ferror(address_file)) {
        perror("Error reading address file");
        fclose(address_file);
        fclose(backing_store);
        return EXIT_FAILURE;
    }

    print_statistics();
    fclose(address_file);
    fclose(backing_store);
    return EXIT_SUCCESS;
}
#endif /* VM_NO_MAIN */
