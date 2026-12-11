module Demo.Lib

/// A shape.
type Shape =
    | Circle of float
    | Square of float

type Point = { X: int; Y: int }

let area shape =
    match shape with
    | Circle r -> 3.14 * r * r
    | Square s -> s * s

let answer = 42

(* block
   comment *)
let greet (name: string) = printfn "Hello %s" name
