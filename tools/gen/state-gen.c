/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * state-gen: generate owners' structs and functions from a state schema.
 *
 *	state-gen [-I dir] [-e engine] [-o root] [-r rules] schema
 *
 * Reads one schema file (state_schema.c) and writes, under root, the
 * files its output line names: the types header, the functions header,
 * for public owners the source and for private owners the private include
 * (state_emit.c). Whether the schema's declarations make sense together
 * is decided by Datalog rules, tools/gen/state.dl, which the vendored
 * awklog engine evaluates in an awk subprocess: state-gen writes the
 * schema's facts, runs awk on them and on the rules, and reads back the
 * rows that say which fields each set covers.
 *
 * The run has six stages, and no output changes unless the first five
 * succeed: read the schema; write its facts into a temporary directory
 * under root; run the rules, any awklog error, warning or violated
 * constraint failing the run; read the rows, refusing any not in the
 * shape the rules give; emit the outputs into memory, refusing a
 * generated name that meets another or a macro of a header they
 * include; then write each output to a temporary file beside it and
 * rename it into place. The temporary directory goes on every exit
 * unless STATE_GEN_KEEP is set, which keeps it and names it, so the
 * facts can be queried by hand. The outputs depend on the schema's bytes
 * and its path as given alone.
 *
 * Exit status: 0 on success, 1 after a diagnostic: "SCHEMA:LINE:
 * message" for a refused line, a line naming the schema followed by
 * awklog's own diagnostics, or "state-gen: message". A failure before
 * the first rename leaves every output as it was; a failed rename leaves
 * the outputs renamed before it replaced, each complete.
 */

#include <sys/stat.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/cdefs.h>

#include "core/schema.h"
#include "declared.h"
#include "state_emit.h"
#include "state_schema.h"

#define PATH_BYTES		4096
/* The most -I directories, besides the two defaults. */
#define MAX_INCLUDE_DIRS	16
/* The most bytes of awk output read: far more than three rows a line. */
#define MAX_RULES_OUTPUT	(4 * 1024 * 1024)

/* The rows' sets, one block each. */
static const uint32_t block_sets[] = {
	CM2_SCHEMA_SAVED, CM2_SCHEMA_COMPARED, CM2_SCHEMA_RESET
};

/*
 * The queries, one per block, in the order of block_sets. Each prints
 * the schema lines of the fields one set covers.
 */
#define RULES_QUERIES		"covers(saved, Line)?\n" \
				"covers(compared, Line)?\n" \
				"covers(reset, Line)?"

/*
 * The facts state-gen feeds the rules, with their columns before the
 * schema line each ends in. This one table gives both the facts' shapes
 * and the rule that defines each predicate even when it has no fact.
 */
typedef enum fact {
	FACT_OWNER,		/* owner(O, Form, Line) */
	FACT_HOOK,		/* hook(O, Hook, Line) */
	FACT_RESET_KIND,	/* reset_kind(O, K, Line) */
	FACT_FIELD,		/* field(O, F, Kind, Role, Line) */
	FACT_ARRAY,		/* array(O, F, Line) */
	FACT_NESTS,		/* nests(O, F, N, Line) */
	FACT_RULE,		/* rule(O, F, K, Rule, Line) */
	FACT_RESTORE,		/* restore(O, F, Line) */
	FACT_CHECKED,		/* checked(O, F, Line) */
	FACT_LIVE,		/* live(O, F, Line) */
	FACT_UNLESS,		/* unless(O, F, G, Line) */
	FACT_LENGTH,		/* length(O, F, G, Line) */
	FACT_MEMBER,		/* member(O, M, Line) */
	FACT_COUNT
} fact_t;

#define MAX_FACT_COLUMNS	4

static const struct {
	const char	*name;
	unsigned int	 columns;
} facts[FACT_COUNT] = {
	[FACT_OWNER] = { "owner", 2 },
	[FACT_HOOK] = { "hook", 2 },
	[FACT_RESET_KIND] = { "reset_kind", 2 },
	[FACT_FIELD] = { "field", 4 },
	[FACT_ARRAY] = { "array", 2 },
	[FACT_NESTS] = { "nests", 3 },
	[FACT_RULE] = { "rule", 4 },
	[FACT_RESTORE] = { "restore", 2 },
	[FACT_CHECKED] = { "checked", 2 },
	[FACT_LIVE] = { "live", 2 },
	[FACT_UNLESS] = { "unless", 3 },
	[FACT_LENGTH] = { "length", 3 },
	[FACT_MEMBER] = { "member", 2 },
};

/* What the command line gives, and the temporary directory. */
typedef struct run {
	const char	*schema_path;
	const char	*root;
	const char	*engine;
	const char	*rules;
	const char	*include_dirs[MAX_INCLUDE_DIRS + 2];
	size_t		 dir_count;
	char		 directory[PATH_BYTES];	/* "" until made */
	bool		 keep;
} run_t;

/* One output: its path under root, its text and its temporary file. */
typedef struct output {
	const char	*path;		/* relative, from the output line */
	char		 target[PATH_BYTES];
	char		 temporary[PATH_BYTES];
	bool		 written;	/* the temporary file exists */
} output_t;

static bool	read_file(const char *path, size_t limit, char **text,
		    size_t *length);
static void	write_facts(const ss_schema_t *schema, text_t *out);
static void	put_fact(text_t *out, fact_t fact, const char *const *columns,
		    unsigned int line);
static bool	make_directory(run_t *run);
static bool	write_file(const char *path, const text_t *text);
static bool	run_rules(const run_t *run, char **rows, size_t *length);
static bool	spawn_awk(const run_t *run, const char *awk,
		    const char *facts_path, const char *out_path,
		    const char *err_path, pid_t *pid);
static bool	wait_for(pid_t pid, const char *awk);
static bool	operand_path(const char *path, char *out, size_t size);
static bool	apply_rows(const char *schema_path, ss_schema_t *schema,
		    const char *rows, size_t length);
static bool	parse_row(const char *text, size_t length, unsigned long *line);
static bool	parse_row(const char *text, size_t length, unsigned long *line);
static bool	refuse_rows(const char *schema_path, const char *message,
		    unsigned int output_line);
static bool	check_names(const run_t *run, const ss_schema_t *schema,
		    const text_t *texts, declared_t *declared);
static bool	name_outputs(const run_t *run, const ss_schema_t *schema,
		    output_t *outputs);
static bool	write_outputs(output_t *outputs, const text_t *texts);
static bool	write_temporary(output_t *output, const text_t *text,
		    mode_t mode);
static void	remove_temporaries(output_t *outputs);
static void	remove_directory(run_t *run);
static void	remove_directory_at_exit(void);
static void	usage(void) CM2_NORETURN;

/*
 * The run whose temporary directory every exit removes: main()'s return,
 * and se_fail()'s exit(1) from any stage.
 */
static run_t	*exiting_run;

int
main(int argc, char *argv[])
{
	static ss_schema_t schema;
	static output_t outputs[SS_OUTPUT_COUNT];
	/* Static, so the exit handler can still reach it after main(). */
	static run_t run = {
		.root = ".",
		.engine = "third_party/awklog/awklog.awk",
		.rules = "tools/gen/state.dl",
		.include_dirs = { "include", "src" },
		.dir_count = 2,
	};
	text_t texts[SS_OUTPUT_COUNT] = { { 0 } }, facts_text = { 0 };
	declared_t declared = { 0 };
	ss_error_t error;
	char *source = NULL, *rows = NULL, facts_path[PATH_BYTES];
	size_t source_length, rows_length;
	int option, status = 1;

	while ((option = getopt(argc, argv, "I:e:o:r:")) != -1) {
		switch (option) {
		case 'I':
			if (run.dir_count == CM2_NITEMS(run.include_dirs))
				se_fail("more than %d -I directories",
				    MAX_INCLUDE_DIRS);
			run.include_dirs[run.dir_count++] = optarg;
			break;
		case 'e':
			run.engine = optarg;
			break;
		case 'o':
			run.root = optarg;
			break;
		case 'r':
			run.rules = optarg;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 1)
		usage();
	run.schema_path = argv[0];
	run.keep = getenv("STATE_GEN_KEEP") != NULL;
	exiting_run = &run;
	if (atexit(remove_directory_at_exit) != 0) {
		(void)fprintf(stderr, "state-gen: cannot register the exit "
		    "handler\n");
		return (1);
	}

	/*
	 * Read the schema, and name the outputs before anything is made. A
	 * byte past the reader's limit is read too, so the reader refuses
	 * the file in its own words.
	 */
	if (!read_file(run.schema_path, SS_MAX_BYTES + 1, &source,
	    &source_length))
		goto done;
	if (!ss_read(run.schema_path, source, source_length, &schema,
	    &error)) {
		(void)fprintf(stderr, "%s\n", error.message);
		goto done;
	}
	if (!name_outputs(&run, &schema, outputs))
		goto done;

	/* Run the rules on the schema's facts and take their rows. */
	if (!make_directory(&run))
		goto done;
	write_facts(&schema, &facts_text);
	(void)snprintf(facts_path, sizeof(facts_path), "%s/facts.dl",
	    run.directory);
	if (!write_file(facts_path, &facts_text))
		goto done;
	if (!run_rules(&run, &rows, &rows_length))
		goto done;
	if (!apply_rows(run.schema_path, &schema, rows, rows_length))
		goto done;

	/* Emit, check the names the outputs declare, then write. */
	se_emit(&schema, run.schema_path, texts, &declared);
	if (!check_names(&run, &schema, texts, &declared))
		goto done;
	if (!write_outputs(outputs, texts))
		goto done;
	status = 0;

done:
	free(source);
	free(rows);
	text_free(&facts_text);
	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++)
		text_free(&texts[i]);
	declared_free(&declared);
	ss_free(&schema);
	return (status);
}

/* Read a file of at most limit bytes; one byte more is refused. */
static bool
read_file(const char *path, size_t limit, char **text, size_t *length)
{
	FILE *file;
	char *bytes;
	size_t got;

	file = fopen(path, "rb");
	if (file == NULL) {
		(void)fprintf(stderr, "state-gen: %s: %s\n", path,
		    strerror(errno));
		return (false);
	}
	bytes = malloc(limit + 1);
	if (bytes == NULL) {
		(void)fprintf(stderr, "state-gen: out of memory\n");
		(void)fclose(file);
		return (false);
	}
	got = fread(bytes, 1, limit + 1, file);
	if (ferror(file) || got > limit) {
		(void)fprintf(stderr, "state-gen: %s: %s\n", path,
		    got > limit ? "too large" : "cannot read");
		(void)fclose(file);
		free(bytes);
		return (false);
	}
	(void)fclose(file);
	*text = bytes;
	*length = got;
	return (true);
}

/*
 * The schema as facts, each ending in its schema line. Every column is a
 * checked name or one of a few constant symbols, so nothing needs
 * escaping. A rule "p(A, ...) :- p(A, ...)." defines each predicate
 * first, so one with no fact is empty rather than undefined, which
 * awklog would warn of.
 */
static void
write_facts(const ss_schema_t *schema, text_t *out)
{
	static const char *const forms[] = {
		[SS_FORM_GENERATED] = "generated",
		[SS_FORM_PRIVATE] = "private",
		[SS_FORM_DECLARED] = "declared",
	};
	static const char *const kinds[] = {
		[SS_KIND_UINT] = "uint",
		[SS_KIND_BOOL] = "bool",
		[SS_KIND_ENUM] = "enum",
		[SS_KIND_BYTES] = "bytes",
		[SS_KIND_PROV] = "prov",
		[SS_KIND_RECORD] = "record",
		[SS_KIND_OWNER] = "owner",
	};
	static const char *const roles[] = {
		[SS_ROLE_CANONICAL] = "canonical",
		[SS_ROLE_PARAMETER] = "parameter",
		[SS_ROLE_TRANSIENT] = "transient",
	};
	static const char *const rules[] = {
		[SS_RULE_KEEP] = "keep",
		[SS_RULE_ZERO] = "zero",
		[SS_RULE_VALUE] = "value",
		[SS_RULE_NESTED] = "nested",
		[SS_RULE_HOOK] = "hook",
	};
	static const char *const variables = "ABCDE";

	text_put(out, "%% Facts of %s, written by tools/gen/state-gen.\n",
	    schema->outputs[SS_OUTPUT_TYPES]);
	for (fact_t f = 0; f < FACT_COUNT; f++) {
		text_t columns = { 0 };

		for (unsigned int c = 0; c <= facts[f].columns; c++)
			text_put(&columns, "%s%c", c > 0 ? ", " : "",
			    variables[c]);
		text_put(out, "%s(%s) :- %s(%s).\n", facts[f].name,
		    text_string(&columns), facts[f].name,
		    text_string(&columns));
		text_free(&columns);
	}

	for (uint32_t o = 0; o < schema->owner_count; o++) {
		const ss_owner_t *owner = &schema->owners[o];
		const char *columns[MAX_FACT_COLUMNS];

		columns[0] = owner->name;
		columns[1] = forms[owner->form];
		put_fact(out, FACT_OWNER, columns, owner->line);
		if ((owner->hooks & SS_HOOK_RELATIONS) != 0) {
			columns[1] = "relations";
			put_fact(out, FACT_HOOK, columns, owner->line);
		}
		if ((owner->hooks & SS_HOOK_RESET) != 0) {
			columns[1] = "reset";
			put_fact(out, FACT_HOOK, columns, owner->line);
		}
		if ((owner->hooks & SS_HOOK_LIVE) != 0) {
			columns[1] = "live";
			put_fact(out, FACT_HOOK, columns, owner->line);
		}
		for (uint32_t k = 0; k < owner->reset_count; k++) {
			columns[1] = owner->reset_kinds[k];
			put_fact(out, FACT_RESET_KIND, columns,
			    owner->reset_lines[k]);
		}
		for (uint32_t m = 0; m < owner->member_count; m++) {
			const ss_member_t *member =
			    &schema->members[owner->first_member + m];

			columns[1] = member->name;
			put_fact(out, FACT_MEMBER, columns, member->line);
		}
	}

	for (uint32_t i = 0; i < schema->field_count; i++) {
		const ss_field_t *field = &schema->fields[i];
		const char *columns[MAX_FACT_COLUMNS];
		unsigned int line = field->line;

		columns[0] = schema->owners[field->owner].name;
		columns[1] = field->name;
		columns[2] = kinds[field->kind];
		columns[3] = roles[field->role];
		put_fact(out, FACT_FIELD, columns, line);
		if (field->array)
			put_fact(out, FACT_ARRAY, columns, line);
		if (field->kind == SS_KIND_OWNER) {
			columns[2] = schema->owners[field->nested].name;
			put_fact(out, FACT_NESTS, columns, line);
		}
		if (field->restore_given)
			put_fact(out, FACT_RESTORE, columns, line);
		if (field->check)
			put_fact(out, FACT_CHECKED, columns, line);
		if (field->live)
			put_fact(out, FACT_LIVE, columns, line);
		if (field->unless != SS_NONE) {
			columns[2] = schema->fields[field->unless].name;
			put_fact(out, FACT_UNLESS, columns, line);
		}
		if (field->length != SS_NONE) {
			columns[2] = schema->fields[field->length].name;
			put_fact(out, FACT_LENGTH, columns, line);
		}
		for (uint32_t r = 0; r < field->rule_count; r++) {
			columns[2] = field->rules[r].reset_kind;
			columns[3] = rules[field->rules[r].kind];
			put_fact(out, FACT_RULE, columns, line);
		}
	}
}

/* One fact: its predicate's columns, then the schema line. */
static void
put_fact(text_t *out, fact_t fact, const char *const *columns,
    unsigned int line)
{
	text_put(out, "%s(", facts[fact].name);
	for (unsigned int c = 0; c < facts[fact].columns; c++)
		text_put(out, "%s, ", columns[c]);
	text_put(out, "%u).\n", line);
}

/* The temporary directory for the facts and awk's output, under root. */
static bool
make_directory(run_t *run)
{
	int needed;

	needed = snprintf(run->directory, sizeof(run->directory),
	    "%s/.state-gen.XXXXXX", run->root);
	if (needed < 0 || (size_t)needed >= sizeof(run->directory)) {
		run->directory[0] = '\0';
		(void)fprintf(stderr, "state-gen: %s: path too long\n",
		    run->root);
		return (false);
	}
	if (mkdtemp(run->directory) == NULL) {
		(void)fprintf(stderr, "state-gen: %s: %s\n", run->directory,
		    strerror(errno));
		run->directory[0] = '\0';
		return (false);
	}
	return (true);
}

static bool
write_file(const char *path, const text_t *text)
{
	FILE *file;
	size_t written;
	int closed;

	file = fopen(path, "wb");
	if (file == NULL) {
		(void)fprintf(stderr, "state-gen: %s: %s\n", path,
		    strerror(errno));
		return (false);
	}
	written = fwrite(text_string(text), 1, text->length, file);
	closed = fclose(file);
	if (written != text->length || closed != 0) {
		(void)fprintf(stderr, "state-gen: %s: cannot write\n", path);
		return (false);
	}
	return (true);
}

/*
 * Run awk on the engine, the facts and the rules, and return what it
 * printed. An exit other than 0, a signal or any byte on standard error
 * fails the run, which prints a line naming the schema, then awk's
 * standard error, where awklog reports violated constraints.
 */
static bool
run_rules(const run_t *run, char **rows, size_t *length)
{
	char facts_path[PATH_BYTES], out_path[PATH_BYTES];
	char err_path[PATH_BYTES];
	const char *awk;
	char *messages = NULL;
	size_t message_length;
	pid_t pid;
	bool exited_cleanly;

	awk = getenv("AWK");
	if (awk == NULL || *awk == '\0')
		awk = "awk";
	(void)snprintf(facts_path, sizeof(facts_path), "%s/facts.dl",
	    run->directory);
	(void)snprintf(out_path, sizeof(out_path), "%s/rows.tsv",
	    run->directory);
	(void)snprintf(err_path, sizeof(err_path), "%s/stderr.txt",
	    run->directory);

	if (!spawn_awk(run, awk, facts_path, out_path, err_path, &pid))
		return (false);
	exited_cleanly = wait_for(pid, awk);
	if (!read_file(err_path, MAX_RULES_OUTPUT, &messages,
	    &message_length))
		return (false);
	if (!exited_cleanly || message_length > 0) {
		(void)fprintf(stderr, "state-gen: %s: the rules refuse the "
		    "schema, or awk failed:\n", run->schema_path);
		(void)fwrite(messages, 1, message_length, stderr);
		free(messages);
		return (false);
	}
	free(messages);
	return (read_file(out_path, MAX_RULES_OUTPUT, rows, length));
}

/*
 * Start awk through posix_spawnp() with an argument vector, standard
 * input from /dev/null, each output stream to its own file, and an
 * environment of exactly PATH, LC_ALL=C and awklog's settings: tab-
 * separated rows, sorted, warnings as errors, and the three queries.
 * Every file operand begins with '/' or "./", so awk never takes one for
 * a variable assignment.
 */
static bool
spawn_awk(const run_t *run, const char *awk, const char *facts_path,
    const char *out_path, const char *err_path, pid_t *pid)
{
	char awk_argument[PATH_BYTES], engine_argument[PATH_BYTES];
	char facts_operand[PATH_BYTES], rules_operand[PATH_BYTES];
	char path_variable[PATH_BYTES + 8], flag_argument[] = "-f";
	char locale_variable[] = "LC_ALL=C";
	char format_variable[] = "AWKLOG_FORMAT=tsv";
	char sort_variable[] = "AWKLOG_SORT=1";
	char werror_variable[] = "AWKLOG_WERROR=1";
	char query_variable[] = "AWKLOG_QUERY=" RULES_QUERIES;
	char *arguments[] = { awk_argument, flag_argument, engine_argument,
	    facts_operand, rules_operand, NULL };
	char *environment[] = { path_variable, locale_variable,
	    format_variable, sort_variable, werror_variable, query_variable,
	    NULL };
	posix_spawn_file_actions_t actions;
	const char *path;
	int needed[3], error;

	path = getenv("PATH");
	if (path == NULL)
		path = "/usr/bin:/bin";
	needed[0] = snprintf(awk_argument, sizeof(awk_argument), "%s", awk);
	needed[1] = snprintf(engine_argument, sizeof(engine_argument), "%s",
	    run->engine);
	needed[2] = snprintf(path_variable, sizeof(path_variable), "PATH=%s",
	    path);
	for (size_t i = 0; i < CM2_NITEMS(needed); i++) {
		if (needed[i] < 0 || (size_t)needed[i] >= PATH_BYTES) {
			(void)fprintf(stderr, "state-gen: a path or PATH is "
			    "too long\n");
			return (false);
		}
	}
	if (!operand_path(facts_path, facts_operand, sizeof(facts_operand)) ||
	    !operand_path(run->rules, rules_operand,
	    sizeof(rules_operand))) {
		(void)fprintf(stderr, "state-gen: a path is too long\n");
		return (false);
	}

	error = posix_spawn_file_actions_init(&actions);
	if (error != 0) {
		(void)fprintf(stderr, "state-gen: cannot prepare %s: %s\n", awk,
		    strerror(error));
		return (false);
	}
	error = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null",
	    O_RDONLY, 0);
	if (error == 0)
		error = posix_spawn_file_actions_addopen(&actions, 1, out_path,
		    O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (error == 0)
		error = posix_spawn_file_actions_addopen(&actions, 2, err_path,
		    O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (error == 0)
		error = posix_spawnp(pid, awk, &actions, NULL, arguments,
		    environment);
	(void)posix_spawn_file_actions_destroy(&actions);
	if (error != 0) {
		(void)fprintf(stderr, "state-gen: %s: cannot start %s: %s\n",
		    run->schema_path, awk, strerror(error));
		return (false);
	}
	return (true);
}

/* Wait for awk; true when it exited with status 0. */
static bool
wait_for(pid_t pid, const char *awk)
{
	int status;

	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) {
			(void)fprintf(stderr, "state-gen: waiting for %s: %s\n",
			    awk, strerror(errno));
			return (false);
		}
	}
	if (WIFSIGNALED(status)) {
		(void)fprintf(stderr, "state-gen: %s stopped on signal %d\n",
		    awk, WTERMSIG(status));
		return (false);
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		(void)fprintf(stderr, "state-gen: %s exited with status %d\n",
		    awk, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		return (false);
	}
	return (true);
}

/*
 * A file operand awk cannot take for a variable assignment: an absolute
 * path as it is, a relative one after "./", so a root named "a=b" still
 * names a file.
 */
static bool
operand_path(const char *path, char *out, size_t size)
{
	int needed;

	needed = snprintf(out, size, "%s%s", path[0] == '/' ? "" : "./",
	    path);
	return (needed >= 0 && (size_t)needed < size);
}

/*
 * The rules print three blocks, one per query of RULES_QUERIES, each but
 * the last ended by an empty line. A row is the decimal schema line of a
 * field the block's set covers, sorted numerically. Anything else means
 * the engine or the rules are not what state-gen expects, an internal
 * error: rows not in three blocks, a row naming no field line, or a
 * block not strictly increasing. Refusals name the line of awk's output.
 */
static bool
apply_rows(const char *schema_path, ss_schema_t *schema, const char *rows,
    size_t length)
{
	uint32_t *field_at_line;	/* SS_NONE: no field on that line */
	unsigned int block = 0, previous = 0, output_line = 0;
	size_t start = 0;
	bool ok = false;

	field_at_line = calloc(schema->line_count + 1,
	    sizeof(field_at_line[0]));
	if (field_at_line == NULL)
		se_fail("out of memory");
	for (unsigned int l = 0; l <= schema->line_count; l++)
		field_at_line[l] = SS_NONE;
	for (uint32_t i = 0; i < schema->field_count; i++)
		field_at_line[schema->fields[i].line] = i;

	while (start < length) {
		size_t end = start;
		unsigned long line;

		while (end < length && rows[end] != '\n')
			end++;
		output_line++;
		if (end == start) {
			block++;
			previous = 0;
			if (block >= CM2_NITEMS(block_sets)) {
				refuse_rows(schema_path,
				    "more than three blocks", output_line);
				goto done;
			}
			start = end + 1;
			continue;
		}
		if (!parse_row(rows + start, end - start, &line)) {
			refuse_rows(schema_path,
			    "a row that is no line number", output_line);
			goto done;
		}
		if (line > schema->line_count ||
		    field_at_line[line] == SS_NONE) {
			refuse_rows(schema_path,
			    "a row naming no field line", output_line);
			goto done;
		}
		if (line <= previous) {
			refuse_rows(schema_path, "rows out of order",
			    output_line);
			goto done;
		}
		schema->fields[field_at_line[line]].sets |= block_sets[block];
		previous = (unsigned int)line;
		start = end + 1;
	}
	if (block != CM2_NITEMS(block_sets) - 1) {
		refuse_rows(schema_path, "fewer than three blocks",
		    output_line);
		goto done;
	}
	ok = true;

done:
	free(field_at_line);
	return (ok);
}

/*
 * A row's schema line: decimal digits alone, at most SS_MAX_LINES. The
 * guard refuses a digit once the value passes SS_MAX_LINES, so the value
 * never exceeds SS_MAX_LINES * 10 + 9 and cannot overflow.
 */
static bool
parse_row(const char *text, size_t length, unsigned long *line)
{
	unsigned long value = 0;

	for (size_t i = 0; i < length; i++) {
		if (text[i] < '0' || text[i] > '9' || value > SS_MAX_LINES)
			return (false);
		value = value * 10 + (unsigned long)(text[i] - '0');
	}
	*line = value;
	return (true);
}

static bool
refuse_rows(const char *schema_path, const char *message,
    unsigned int output_line)
{
	(void)fprintf(stderr, "state-gen: internal error: the rules' output "
	    "for %s: %s at row %u\n", schema_path, message, output_line);
	return (false);
}

/*
 * Refuse a generated name that meets another or a macro of a header the
 * outputs include, as microword-gen does.
 */
static bool
check_names(const run_t *run, const ss_schema_t *schema, const text_t *texts,
    declared_t *declared)
{
	declared_output_t outputs[SS_OUTPUT_COUNT];
	size_t count = 0;

	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++) {
		if (schema->outputs[i] == NULL)
			continue;
		outputs[count].path = schema->outputs[i];
		outputs[count].text = text_string(&texts[i]);
		outputs[count].length = texts[i].length;
		outputs[count].header = i != SS_OUTPUT_SOURCE;
		count++;
	}
	return (declared_check(declared, "state-gen", run->schema_path,
	    outputs, count, run->include_dirs, run->dir_count));
}

/*
 * Each output's target path and the mkstemp() template of its temporary
 * file, both under root; false, with a diagnostic, when they do not fit.
 */
static bool
name_outputs(const run_t *run, const ss_schema_t *schema, output_t *outputs)
{
	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++) {
		output_t *output = &outputs[i];
		int target, temporary;

		output->path = schema->outputs[i];
		if (output->path == NULL)
			continue;
		target = snprintf(output->target, sizeof(output->target),
		    "%s/%s", run->root, output->path);
		temporary = snprintf(output->temporary,
		    sizeof(output->temporary), "%s.tmp.XXXXXX",
		    output->target);
		if (target < 0 || (size_t)target >= sizeof(output->target) ||
		    temporary < 0 ||
		    (size_t)temporary >= sizeof(output->temporary)) {
			(void)fprintf(stderr, "state-gen: %s: path too long\n",
			    run->root);
			return (false);
		}
	}
	return (true);
}

/*
 * Write each output to a temporary file in its target directory; only
 * when all are written, rename them into place one after another.
 */
static bool
write_outputs(output_t *outputs, const text_t *texts)
{
	mode_t umask_bits;

	/* umask() can only be read by setting it; put it back at once. */
	umask_bits = umask(022);
	(void)umask(umask_bits);

	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++) {
		if (outputs[i].path == NULL)
			continue;
		if (!write_temporary(&outputs[i], &texts[i],
		    (mode_t)(0666 & ~umask_bits))) {
			remove_temporaries(outputs);
			return (false);
		}
	}
	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++) {
		output_t *output = &outputs[i];

		if (output->path == NULL)
			continue;
		if (rename(output->temporary, output->target) != 0) {
			(void)fprintf(stderr, "state-gen: %s: %s\n",
			    output->target, strerror(errno));
			remove_temporaries(outputs);
			return (false);
		}
		output->written = false;
	}
	return (true);
}

/*
 * Create the output's temporary file with the given mode and write its
 * text; false, with a diagnostic, on any failure. output->written is set
 * once the file exists, so the caller can remove it.
 */
static bool
write_temporary(output_t *output, const text_t *text, mode_t mode)
{
	FILE *file;
	size_t written;
	int fd, closed;

	fd = mkstemp(output->temporary);
	if (fd < 0) {
		(void)fprintf(stderr, "state-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		return (false);
	}
	output->written = true;
	/* mkstemp() makes the file private; give it a source's mode. */
	if (fchmod(fd, mode) != 0) {
		(void)fprintf(stderr, "state-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		(void)close(fd);
		return (false);
	}
	file = fdopen(fd, "wb");
	if (file == NULL) {
		(void)fprintf(stderr, "state-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		(void)close(fd);
		return (false);
	}
	written = fwrite(text_string(text), 1, text->length, file);
	closed = fclose(file);
	if (written != text->length || closed != 0) {
		(void)fprintf(stderr, "state-gen: %s: cannot write\n",
		    output->temporary);
		return (false);
	}
	return (true);
}

static void
remove_temporaries(output_t *outputs)
{
	for (size_t i = 0; i < SS_OUTPUT_COUNT; i++) {
		if (outputs[i].written)
			(void)unlink(outputs[i].temporary);
		outputs[i].written = false;
	}
}

/*
 * Remove the temporary directory and the files state-gen made in it, or
 * with STATE_GEN_KEEP keep it and say where it is.
 */
static void
remove_directory(run_t *run)
{
	static const char *const files[] = {
		"facts.dl", "rows.tsv", "stderr.txt",
	};
	char path[PATH_BYTES + 16];

	if (run->directory[0] == '\0')
		return;
	if (run->keep) {
		(void)fprintf(stderr, "state-gen: kept %s\n", run->directory);
		run->directory[0] = '\0';
		return;
	}
	for (size_t i = 0; i < CM2_NITEMS(files); i++) {
		(void)snprintf(path, sizeof(path), "%s/%s", run->directory,
		    files[i]);
		(void)unlink(path);
	}
	(void)rmdir(run->directory);
	run->directory[0] = '\0';
}

static void
remove_directory_at_exit(void)
{
	if (exiting_run != NULL)
		remove_directory(exiting_run);
}

static void
usage(void)
{
	(void)fprintf(stderr, "usage: state-gen [-I dir] [-e engine] "
	    "[-o root] [-r rules] schema\n");
	exit(1);
}
