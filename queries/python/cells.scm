; A line that starts a code cell: "# %%", with an optional title after it.
((comment) @cell
  (#match? @cell "^# ?%%"))
