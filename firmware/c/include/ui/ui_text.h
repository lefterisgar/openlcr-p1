/* Shared UI text/number helpers used by render, menu and manual screens. */
#ifndef OPENLCR_C_UI_TEXT_H
#define OPENLCR_C_UI_TEXT_H

#include <stdbool.h>
#include <stdint.h>

/* Horizontal pixel offset that centers an N-cell (6 px/cell) string on the
 * 21-column 128 px panel. */
uint8_t ui_center_x_cells(uint8_t cells);

/* Number of single-byte display cells in a NUL-terminated string. */
uint8_t ui_text_cells(const char *text);

/* Format an unsigned decimal value into out (capacity >= 11); returns the
 * number of characters written. */
uint8_t ui_format_u32(uint32_t value, char out[11]);

bool ui_text_same(const char *a, const char *b);
void ui_text_copy(char *dst, const char *src, uint8_t cap);

/* Append src to dst (NUL-terminated at dst[*length]) stopping at limit
 * total characters, and update *length. */
void ui_text_append(char *dst, uint8_t *length, const char *src, uint8_t limit);

#endif /* OPENLCR_C_UI_TEXT_H */
