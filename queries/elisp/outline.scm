; Top-level definitions: functions, macros, variables, options, faces, modes.
(source_file
  (function_definition
    name: (symbol) @name) @item)

(source_file
  (macro_definition
    name: (symbol) @name) @item)

(source_file
  (special_form
    [
      "defvar"
      "defconst"
    ]
    .
    (symbol) @name) @item)

(source_file
  (list
    .
    (symbol) @_def
    .
    (symbol) @name
    (#match? @_def "^(defcustom|defface|defgroup|defvar-local|define-minor-mode|define-derived-mode|define-globalized-minor-mode|cl-defun|cl-defmacro|cl-defgeneric|cl-defmethod|cl-defsubst)$")) @item)
