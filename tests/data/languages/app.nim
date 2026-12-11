## A module.
import std/strutils

type
  Point* = object
    x, y: int
  Color = enum
    red, green

proc add*(a, b: int): int =
  result = a + b

func double(x: int): int = x * 2

template twice(body: untyped) =
  body
  body

#[ block
   comment ]#
when isMainModule:
  echo add(1, 2)
