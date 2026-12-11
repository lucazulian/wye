; XML, Wye's own colors over tree-sitter-xml (MIT, see third_party/tree-sitter-xml/LICENSE),
; after the grammar's upstream query, with Wye's capture names.

; Tags and attributes, as in HTML.
(STag (Name) @tag)
(ETag (Name) @tag)
(EmptyElemTag (Name) @tag)
(Attribute (Name) @attribute)
(Attribute (AttValue) @string)

["<" ">" "</" "/>" "<?" "?>" "<!" "<![" "]]>"] @punctuation.bracket
["=" "|" ","] @operator
["*" "?" "+"] @operator
["(" ")" "[" "]"] @punctuation.bracket

(Comment) @comment

; &amp;, &#38;, %entity;
[(EntityRef) (CharRef) (PEReference)] @constant

(CDSect (CDStart) @punctuation.bracket)
(CDSect (CData) @text.literal)

; <?xml version="1.0" encoding="UTF-8"?>
(XMLDecl "xml" @keyword)
["version" "encoding" "standalone"] @attribute
(VersionNum) @number
(EncName) @string
["yes" "no"] @boolean

; Processing instructions.
(PI (PITarget) @keyword)
(StyleSheetPI "xml-stylesheet" @keyword)
(XmlModelPI "xml-model" @keyword)
(PseudoAtt (Name) @attribute)
(PseudoAttValue) @string

; The document type and its internal subset.
["DOCTYPE" "ELEMENT" "ATTLIST" "ENTITY" "NOTATION" "NDATA" "SYSTEM" "PUBLIC" "CDATA"] @keyword
(doctypedecl (Name) @type)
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
[(EntityValue) (SystemLiteral) (PubidLiteral)] @string
