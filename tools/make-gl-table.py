#!/usr/bin/env python3
"""Makes the functions with which iOS's OpenGLES.framework calls Mesa.

    make-gl-table.py functions.txt gl.xml > table.inc

iOS calls each with the engine's context before OpenGL's own arguments. What
is made here makes that context current, drops it, and goes on to Mesa. Where
a line ends in "own", iOS calls the engine's own call_... instead, and that can
go on with the mesa_... made here."""
import re
import sys
import xml.etree.ElementTree as ElementTree


def text(element):
    return " ".join("".join(element.itertext()).split())


def main():
    commands = {}
    for command in ElementTree.parse(sys.argv[2]).getroot().iter("command"):
        proto = command.find("proto")
        if proto is None:
            continue
        name = proto.find("name").text
        result = text(proto)[:-len(name)].strip()
        params = []
        for param in command.findall("param"):
            whole, own = text(param), param.find("name").text
            params.append(re.sub(r"\b%s$" % own, "", whole).strip())
        commands[name] = result, params
    rows = []
    for line in open(sys.argv[1]):
        if line.startswith("#"):
            continue
        offset, name, *own = line.split()
        if name not in commands:        # nothing that Mesa could have either
            continue
        result, params = commands[name]
        i = len(rows)
        typed = "".join(", %s a%d" % (p, n) for n, p in enumerate(params))
        passed = ", ".join("a%d" % n for n in range(len(params)))
        if own:
            print("static %s call_%s(struct engine *e%s);" % (
                result, name, typed))
        print("static %s %s_%s(struct engine *e%s)\n{\n\tENTER(e);\n\t%s"
              "((%s (*)(%s))FUNCTION(e, %d))(%s);\n}\n" % (
                  result, "mesa" if own else "call", name, typed, "" if result == "void" else "return ",
                  result, ", ".join(params) or "void", i, passed))
        rows.append((offset, name))
    print("static const struct function functions[] = {")
    for offset, name in rows:
        print('\t{ 0x%s, "%s", (void *)call_%s },' % (offset, name, name))
    print("};\n#define FUNCTIONS %d" % len(rows))


if __name__ == "__main__":
    main()
