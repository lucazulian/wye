; DTD, Wye's own colors over tree-sitter-xml's DTD grammar (MIT, see
; third_party/tree-sitter-xml/LICENSE); the same as an internal subset in queries/xml/.

["<?" "?>" "<!" "<![" "]]>" ">"] @punctuation.bracket
["(" ")" "["] @punctuation.bracket
["=" "|" "," "*" "?" "+"] @operator

(Comment) @comment

; <?xml version="1.0" encoding="UTF-8"?>
(TextDecl "xml" @keyword)
["version" "encoding"] @attribute
(VersionNum) @number
(EncName) @string
(PI (PITarget) @keyword)

; <![INCLUDE[ ... ]]>
(conditionalSect ["IGNORE" "INCLUDE"] @keyword)

["ELEMENT" "ATTLIST" "ENTITY" "NOTATION" "NDATA" "SYSTEM" "PUBLIC"] @keyword
(elementdecl (Name) @tag)
(contentspec (_ (Name) @tag))
(AttlistDecl (Name) @tag)
(AttDef (Name) @attribute)
(GEDecl (Name) @constant)
(PEDecl (Name) @constant)
(PEDecl "%" @operator)
(NotationDecl (Name) @constant)
(NDataDecl (Name) @constant)
[(StringType) (TokenizedType)] @type.builtin
(NotationType "NOTATION" @type.builtin)
["#PCDATA" "EMPTY" "ANY" "#REQUIRED" "#IMPLIED" "#FIXED"] @constant.builtin
(Enumeration (Nmtoken) @string)
[(EntityValue) (AttValue) (SystemLiteral) (PubidLiteral)] @string

; &amp;, &#38;, %entity;
[(EntityRef) (CharRef) (PEReference)] @constant
