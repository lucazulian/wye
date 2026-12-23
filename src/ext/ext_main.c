// wye-ext: the tool of an extension's author. Everything it does is ext/tool.h's; this is
// the program around it.
#include "ext/tool.h"

#include <stdio.h>

int main(int argc, char **argv) {
    ByteBuf out = {0}, err = {0};
    int status = ext_tool(argc, argv, &out, &err);
    if (out.len) fwrite(out.items, 1, out.len, stdout);
    if (err.len) fwrite(err.items, 1, err.len, stderr);
    array_free(&out);
    array_free(&err);
    return status;
}
