static int search_tlb(int page_number)
{
    /* Return the frame on a valid hit and count the hit, if not -1.
     * A hit does not touch insertion_order, so FIFO order is unchanged.
     */
    for (int i = 0; i < TLB_SIZE; i++) {
        if (tlb[i].valid && tlb[i].page_number == page_number) {
            tlb_hits++;
            return tlb[i].frame_number;
        }
    }
    return -1;
}

static void update_tlb(int page_number, int frame_number)
{
    int slot = -1;

    /* fix the frame in place. No duplicates valid entries, and insertion_order is left alone */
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

    /* replace the valid entry with the oldest insertion_order. */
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