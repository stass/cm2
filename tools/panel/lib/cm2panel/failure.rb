# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause

module Cm2panel
  # A failure that ends the viewer with status 1. Its message is the one
  # line the viewer writes on its standard error; it never holds the token
  # or a byte a client sent.
  class Failure < StandardError
  end
end
