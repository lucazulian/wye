; tree-sitter-clojure only knows the shapes of the reader: which list is a
; definition is told by its first word.
(sym_name) @variable
(sym_ns) @namespace
(kwd_lit) @string.special.symbol
(num_lit) @number
[(str_lit) (regex_lit) (char_lit)] @string
[(bool_lit) (nil_lit)] @constant.builtin
[(comment) (dis_expr)] @comment

["(" ")" "[" "]" "{" "}"] @punctuation.bracket

(list_lit . (sym_lit name: (sym_name) @function))
(anon_fn_lit . (sym_lit name: (sym_name) @function))

; The name being defined.
(list_lit
  . (sym_lit name: (sym_name) @keyword)
  . (sym_lit name: (sym_name) @function)
  (#match? @keyword "^(defn-?|defmacro|defmulti|defmethod|deftest|definline)$"))

(list_lit
  . (sym_lit name: (sym_name) @keyword)
  . (sym_lit name: (sym_name) @type)
  (#match? @keyword "^(ns|in-ns|defrecord|deftype|defprotocol|definterface)$"))

(list_lit
  . (sym_lit !namespace name: (sym_name) @keyword)
  (#match? @keyword "^(def[a-z-]*|fn|let|letfn|loop|recur|if|if-let|if-not|if-some|when|when-let|when-not|when-some|when-first|cond|condp|cond->|cond->>|case|do|doseq|dotimes|doto|for|while|try|catch|finally|throw|binding|quote|var|new|set!|ns|in-ns|require|import|use|refer|extend-type|extend-protocol|reify|proxy|and|or|as->|some->|some->>|->|->>|monitor-enter|monitor-exit)$"))
