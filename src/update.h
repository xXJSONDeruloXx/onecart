/* Updates from the card: a release's onecart-<version>.update.zip copied into the card's root is installed at the next power-on. */
#pragma once

/* The update in card's root, if there is one, checked and installed into onecart/ with a progress screen. 1 when it was installed (the
 * zip is deleted and the handheld must restart into it); 0 when there was none, or it was damaged (renamed to .failed, nothing written). */
int update_from_card(const char *card);
