// base/xml: a small XML reader, for the files of other tools (a chip's register description).
//
// It hands out the document one piece at a time: an element opening, text, an element
// closing. Nothing is allocated and nothing is built; names and text are slices of the
// source. It reads what such files hold (elements, attributes, text, comments, CDATA, the
// five named entities and numbered ones) and nothing of DTDs: a document type declaration
// is skipped, and entities defined there are left as written.
//
// The input is not trusted: a document that does not nest, or nests deeper than
// XML_MAX_DEPTH, ends in XML_ERROR, never in a crash or an endless loop.
#ifndef WYE_XML_H
#define WYE_XML_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define XML_MAX_DEPTH 64

typedef enum XmlEvent {
    XML_OPEN,  // <name ...>: name and attrs are set; <name/> gives XML_OPEN then XML_CLOSE
    XML_CLOSE, // </name>: name is set
    XML_TEXT,  // text between tags, as written (see xml_decode); never only white space,
               // unless keep_space is set
    XML_END,   // the document is over
    XML_ERROR, // it is not well formed; error says how
} XmlEvent;

typedef struct Xml {
    Str src;
    usize pos;
    Str name;  // of the element opened or closed
    Str attrs; // what follows the name inside an opening tag
    Str text;
    bool cdata; // the text came from a CDATA section: it is not to be decoded
    // Set by the caller: XML_TEXT also for text that is only white space, inside the
    // document's element, where a format gives it a meaning (a space between two runs).
    bool keep_space;
    const char *error;
    u32 depth;         // of the element last opened and not yet closed
    bool closing_self; // the next event is the XML_CLOSE of a <name/>
    Str open[XML_MAX_DEPTH];
} Xml;

void xml_init(Xml *x, Str src);
XmlEvent xml_next(Xml *x);
// After XML_OPEN: skips to past the element's end. False when the document ends first.
bool xml_skip(Xml *x);
// After XML_OPEN: the element's text, trimmed and decoded: the first piece of its own, and
// none of its child elements', which are skipped. The reader is left past the element's end.
// False when the document ends first.
bool xml_leaf(Xml *x, Arena *arena, Str *text);
// The value of an attribute of the element just opened, decoded. False when it has none.
bool xml_attr(const Xml *x, Arena *arena, const char *name, Str *value);
// Text with its entities replaced: &lt; &gt; &amp; &quot; &apos; &#10; &#x1F;. What is not an
// entity it knows stays as written.
Str xml_decode(Arena *arena, Str raw);

#endif
