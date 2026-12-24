// Between store.c and store_file.c only.
#ifndef UI_STORE_FILE_H
#define UI_STORE_FILE_H
#include "store.h"

void store_file_free(StoreFile *f);  // waits for the thread; NULL is fine
#endif
