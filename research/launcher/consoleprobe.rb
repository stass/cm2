# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# consoleprobe.rb: whether IO#console_mode, of Ruby's io/console, saves a
# terminal's mode so that IO#console_mode= restores it after the terminal
# has been put in raw mode: by this process with IO#raw!, and by another
# process with "stty raw -echo", as a QEMU killed in raw mode would leave
# it. The terminal is the slave side of a pseudo-terminal from PTY.open,
# so the probe needs no terminal of its own. Each state is read as
# IO#echo? and as the mode "stty -g" prints with the terminal as its
# standard input, shown as the fields that differ from the start. A
# restore that turns canonical mode back on can leave the state bit
# PENDIN ("retype pending input" in <sys/termios.h>, 0x20000000 in
# lflag) set until the next read, so after each restore the probe types a
# line on the master side, reads it from the terminal and reads the mode
# again. Scratch measurement for docs/host-measurements.md section 10,
# for docs/design-frontend.md 6.8 (step 11, an interactive run's terminal
# mode); outside the build and make check.
#
#   ruby research/launcher/consoleprobe.rb
#
# Prints one line per state of the terminal.

require "io/console"
require "pty"

STTY = "/bin/stty"

# The terminal's whole mode, in the form stty prints for saving it.
def saved_form(tty)
  IO.popen([STTY, "-g"], in: tty, &:read).chomp
end

# A saved form's fields by name; the first, the form's version, has no
# value.
def fields(form)
  form.split(":").to_h do |field|
    name, value = field.split("=", 2)
    [name, value]
  end
end

# The fields of NOW that differ from ORIGINAL's.
def changes(original, now)
  before = fields(original)
  after = fields(now)
  changed = (before.keys | after.keys).reject do |name|
    before[name] == after[name]
  end
  return "equal to the start" if changed.empty?

  changed.map { |name| "#{name} #{before[name]} -> #{after[name]}" }
         .join(", ")
end

def show(state, tty, original)
  puts "#{state}: echo? #{tty.echo?}; stty -g " \
       "#{changes(original, saved_form(tty))}"
end

# Types a line on the master side and reads it from the terminal.
def type_and_read(master, tty)
  master.write("x\n")
  master.flush
  abort "consoleprobe: nothing to read within 5 s" unless
      IO.select([tty], nil, nil, 5)
  tty.gets.inspect
end

version = defined?(IO::ConsoleMode::VERSION) ? IO::ConsoleMode::VERSION : "?"
puts "ruby #{RUBY_VERSION}; io-console #{version}"
master, terminal = PTY.open
original = saved_form(terminal)
puts "the terminal at the start: echo? #{terminal.echo?}; stty -g #{original}"
saved = terminal.console_mode
puts "IO#console_mode returned an #{saved.class}"
terminal.console_mode = saved
show("IO#console_mode= with no change before it", terminal, original)

terminal.raw!
show("after IO#raw!", terminal, original)
terminal.console_mode = saved
show("after IO#console_mode=", terminal, original)
read = type_and_read(master, terminal)
show("after a line typed and read (#{read})", terminal, original)

system(STTY, "raw", "-echo", in: terminal, exception: true)
show("after \"stty raw -echo\" from another process", terminal, original)
terminal.console_mode = saved
show("after IO#console_mode=", terminal, original)
read = type_and_read(master, terminal)
show("after a line typed and read (#{read})", terminal, original)
