// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef HDZ_QUICKBAR_H
#define HDZ_QUICKBAR_H

/* Only the child launched by this viewer can reply. A crash or an ordinary
 * exit (0) leaves the radio alone. Commands fit in the wait status byte. */
enum { HDZ_EXIT = 40, HDZ_SEARCH, HDZ_TUNE };

#endif
