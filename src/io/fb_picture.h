/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer's picture: the renderer, which reads the board whole,
 * the display state among it, and the picture's two readers for the
 * inspection functions. The include check admits this header only in
 * src/io/fb_picture.c, src/core/inspect.c and cm2-bench (the tests are
 * not checked), and the import check lets no object of the library but
 * inspection's reference these functions, so no step function can read
 * the display state through them.
 */

#ifndef CM2_IO_FB_PICTURE_H
#define CM2_IO_FB_PICTURE_H

#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inspect.h>

struct fb_board;
struct io_part;

/*
 * The picture the board would put on the monitor, for inspection and
 * the tests: width and height and every pixel's colour. picture->rgb must
 * point to CM2_PICTURE_MAX_BYTES bytes; a null pointer is
 * CM2_ERR_INVALID. Allocates nothing and reads nothing but *board.
 */
cm2_status_t	 fb_render(const struct fb_board *board,
		    cm2_picture_t *picture, cm2_error_t *error);

/*
 * The picture's generation: the write commands the board has answered
 * and the restores; 0 without a board.
 */
uint64_t	 io_picture_generation(const struct io_part *io);

/*
 * fb_render() on the part's board, under cm2_inspect_picture()'s
 * contract; CM2_ERR_INVALID without a board.
 */
cm2_status_t	 io_picture_render(const struct io_part *io,
		    cm2_picture_t *picture, cm2_error_t *error);

#endif /* CM2_IO_FB_PICTURE_H */
