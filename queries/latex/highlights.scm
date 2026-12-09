; LaTeX. Later patterns win: the general ones come first.

(command_name) @function
(placeholder) @variable.parameter
(key_value_pair key: (_) @property)
(value_literal) @number
(brack_group_argc value: (argc) @number)
(operator) @operator

["{" "}" "[" "]"] @punctuation.bracket

; Environments: \begin and \end, and the name between their braces.
(begin command: _ @keyword name: (curly_group_text (text) @type))
(end command: _ @keyword name: (curly_group_text (text) @type))

; What brings other files in.
(package_include command: _ @keyword.import)
(class_include command: _ @keyword.import)
(latex_include command: _ @keyword.import)
(bibtex_include command: _ @keyword.import)
(bibstyle_include command: _ @keyword.import)
(graphics_include command: _ @keyword.import)
(import_include command: _ @keyword.import)
(verbatim_include command: _ @keyword.import)
(tikz_library_import command: _ @keyword.import)
(path) @string
(glob_pattern) @string
(uri) @text.uri

; Definitions.
(new_command_definition command: _ @keyword)
(old_command_definition command: _ @keyword)
(let_command_definition command: _ @keyword)
(environment_definition command: _ @keyword)
(theorem_definition command: _ @keyword)
(paired_delimiter_definition command: _ @keyword)

; Labels, references and citations.
(label_definition command: _ @keyword)
(label_reference command: _ @keyword)
(label_reference_range command: _ @keyword)
(citation command: _ @keyword)
(label) @label
(citation keys: (curly_group_text_list (text) @label))

; The structure of the document, and its titles.
(part command: _ @keyword text: (curly_group) @text.title)
(chapter command: _ @keyword text: (curly_group) @text.title)
(section command: _ @keyword text: (curly_group) @text.title)
(subsection command: _ @keyword text: (curly_group) @text.title)
(subsubsection command: _ @keyword text: (curly_group) @text.title)
(paragraph command: _ @keyword text: (curly_group) @text.title)
(subparagraph command: _ @keyword text: (curly_group) @text.title)
(title_declaration command: _ @keyword text: (curly_group) @text.title)
(author_declaration command: _ @keyword)
(caption command: _ @keyword)
(enum_item command: _ @keyword)

; Emphasis as it will read.
((generic_command
   command: (command_name) @_name
   arg: (curly_group) @text.strong)
 (#eq? @_name "\\textbf"))
((generic_command
   command: (command_name) @_name
   arg: (curly_group) @text.emphasis)
 (#any-of? @_name "\\emph" "\\textit" "\\textsl"))
((generic_command
   command: (command_name) @_name
   arg: (curly_group) @text.literal)
 (#eq? @_name "\\texttt"))

; Text that is not LaTeX.
(source_code) @text.literal
(verbatim_environment verbatim: (comment) @text.literal)

(line_comment) @comment
(block_comment) @comment
(comment_environment) @comment
