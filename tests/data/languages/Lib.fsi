module Demo.Lib

/// A shape.
type Shape =
    | Circle of radius: float
    | Square of side: float

type Point = { X: int; Y: int }

type Canvas =
    new: width: int * height: int -> Canvas
    member Width: int

(* block
   comment *)
val area: shape: Shape -> float

[<Literal>]
val answer: int = 42

val greet: name: string -> unit
