/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cm2-emu command's parts. main.c dispatches "cm2-emu COMMAND
 * ARGUMENT..." to one command function per file and holds the helpers
 * every command shares; a command is added as its own file and one entry
 * of main.c's command table.
 *
 * A command function runs with argv[0] the command's name, as getopt(3)
 * expects, and returns the tool's exit status: 0 on success, 1 on
 * failure.
 */

#ifndef CM2_TOOLS_CM2_EMU_H
#define CM2_TOOLS_CM2_EMU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "frontend/observer.h"
#include "panel/panel.h"

/* The commands, one per file, and their synopses after "cm2-emu ". */
int		boot_command(int argc, char *argv[]);
extern const char boot_synopsis[];
int		config_command(int argc, char *argv[]);
extern const char config_synopsis[];
int		replay_command(int argc, char *argv[]);
extern const char replay_synopsis[];
int		serve_command(int argc, char *argv[]);
extern const char serve_synopsis[];

/*
 * The machine parameters serve starts from before its flags change them:
 * no budget limit, the default fast paths, the newest cost model and no
 * strict switch. config states the facts of a machine built with them.
 */
void		machine_serve_params(cm2_machine_params_t *params);

/*
 * The CM-2's settings as a command's flags give them: the configuration
 * file of -c, or the -s flags in the order given, borrowed from argv.
 * Every command takes them the same way: settings_init() before getopt,
 * settings_add() for each -s, settings_check() once the flags are read,
 * then settings_load().
 */
typedef struct machine_settings {
	const char	*config_path;	/* -c, or NULL */
	const char	**settings;	/* -s flags */
	size_t		 count;
} machine_settings_t;

/* Make room for the -s flags of a command line of argc arguments. */
void		settings_init(machine_settings_t *settings, int argc);
void		settings_add(machine_settings_t *settings,
		    const char *setting);
void		settings_free(machine_settings_t *settings);

/* Whether -c or any -s was given. */
bool		settings_given(const machine_settings_t *settings);

/* Exit with the usage error when -c and -s were both given. */
void		settings_check(const machine_settings_t *settings,
		    const char *synopsis);

/*
 * Parse the configuration from the file or the flags, through the one
 * configuration parser; false, after its diagnostic on standard error,
 * when it is refused.
 */
bool		settings_load(const machine_settings_t *settings,
		    cm2_config_t *config);

/* Print "usage: cm2-emu SYNOPSIS" on standard error and exit 1. */
void		command_usage(const char *synopsis) CM2_NORETURN;

/*
 * Whether everything printed reached standard output. A full disk or a
 * closed pipe must not look like success.
 */
bool		finish_output(void);

/*
 * A decimal operand from low to high, or exit with the usage error; what
 * names the operand in the diagnostic, such as "-u ns".
 */
uint64_t	parse_number(const char *text, uint64_t low, uint64_t high,
		    const char *what);

/*
 * The fast path -n names, or exit with the usage error of synopsis: the
 * name of one of cm2_fastpath_info()'s entries.
 */
cm2_fastpath_t	parse_fastpath(const char *name, const char *synopsis);

/* How a diagnostic about -G's picture begins. */
#define EMU_NO_PICTURE		"no picture: "

/*
 * What watches a command's route (panel.c): the front panel on -P's
 * descriptor, or none, and the symbol file -y gives it; the pacer, with
 * -R; and, with -G, the picture rendered when the run ends and written
 * once the route has finished. The route gets route_observer, which
 * hands each call on to panel_observer and renders the picture at the
 * end.
 */
typedef struct emu_panel {
	panel_t		*panel;		/* NULL without -P */
	cm2_symbols_t	*symbols;	/* NULL without -y */
	panel_pace_t	 pace;
	fe_observer_t	 panel_observer; /* the panel's and the pacer's */
	fe_observer_t	 route_observer; /* what the route gets */
	bool		 paced;		/* -R */
	const char	*picture_path;	/* -G, or NULL */
	cm2_picture_t	 picture;	/* -G's; rgb NULL without -G */
	bool		 rendered;	/* the picture holds the run's end */
	/* While rendered is false, the diagnostic that says why. */
	char		 render_failure[sizeof(EMU_NO_PICTURE) +
			    CM2_ERROR_MESSAGE_MAX];
} emu_panel_t;

/* What a command asked of what watches its route. */
typedef struct emu_panel_options {
	int		 fd;		/* -P, or -1 */
	bool		 paced;		/* -R */
	const char	*symbols_path;	/* -y, or NULL; only with -P */
	bool		 strict;	/* refuse an unknown or mismatched -y */
	const char	*picture_path;	/* -G, or NULL */
} emu_panel_options_t;

/*
 * The lowest descriptor -P takes: never a standard descriptor, nor
 * serve's felink and control channel on 3 and 4.
 */
#define EMU_PANEL_FD_MIN	5

/* -P's operand, a decimal descriptor of 5 or above, or the usage error. */
int		parse_panel_fd(const char *text);

/* -G's operand, a path that is not empty, or the usage error. */
const char	*parse_picture_path(const char *text, const char *synopsis);

/*
 * Before the machine is built: check -G's path, which needs a machine
 * with a framebuffer and a name that does not exist; load and check the
 * symbol file -y names; open the panel on -P's descriptor with the
 * configuration's identity and the file; and bind the observer. A
 * symbol file that cannot be read, is too large or does not parse is
 * refused; one the known-file table lacks, or built for another model
 * than the configuration's, draws a warning, or under strict a refusal.
 * False, after the diagnostic on standard error, which names no symbol
 * file's path, when -G or the file is refused or the panel cannot be
 * opened; nothing is then left allocated, and the command refuses to
 * start.
 */
bool		emu_panel_open(emu_panel_t *emu,
		    const emu_panel_options_t *options, const cm2_config_t *config);

/* The observer to hand the route, or NULL with none of -P, -R and -G. */
const fe_observer_t *emu_panel_observer(emu_panel_t *emu);

/*
 * Once the route has finished, or when none started: end the panel,
 * free the symbol file and, after a route that started, write -G's
 * picture. For a route that never started, first tell the observer the
 * run ended; it writes no picture. False, after the diagnostic on
 * standard error, when a route started and -G's picture could not be
 * rendered or written; a file it created and could not finish is
 * unlinked. Frees what emu_panel_open() took.
 */
bool		emu_panel_close(emu_panel_t *emu, bool route_started);

/*
 * "cm2-emu: 'path': message" on standard error, the path quoted by
 * cm2_quote_print(): the library never sees a path, so a diagnostic
 * about a file names it here.
 */
void		warn_file(const char *path, const char *message);

#endif /* CM2_TOOLS_CM2_EMU_H */
