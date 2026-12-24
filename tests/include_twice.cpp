// The header must be self-contained, include-guarded, and usable from more
// than one translation unit. Compiling and linking this file is the test.
#include "NBSPSC_Queue.hpp"
#include "NBSPSC_Queue.hpp"

int CapacityFromAnotherTranslationUnit() {
    return NBSPSC_Queue<int, 3>().GetQueueTotalCapacity();
}
