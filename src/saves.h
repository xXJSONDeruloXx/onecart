/* What the game keeps: its battery save, resume state, manual slot and rewind ring, and the background writer that puts them on the card
 * without the game waiting. */
#pragma once
#include <stddef.h>

int save_state(const char *path);
int load_state(const char *path);
/* the battery save from the card into the core */
void load_sram(void);

/* Hands data to the writer thread: sram is copied, a state buffer is taken over (freed by the writer), settings_too writes a copy of
 * the settings as they are now. Newer data replaces what is still waiting; a write that fails is tried again a few seconds later. */
void write_later(const void *sram, size_t sram_n, void *state_buf, size_t state_n, int settings_too);
/* waits until everything handed over is on the card or has failed for good; nothing is retried after this */
void writer_flush(void);
/* the last battery save or autosave could not be written */
int save_failing(void);

void rewind_init(void);
void rewind_push(void);
int rewind_pop(void);
