package shapes

import scala.collection.mutable

/** A shape with an area. */
sealed trait Shape:
  def area: Double

case class Circle(radius: Double) extends Shape:
  def area: Double = math.Pi * radius * radius

object Registry {
  val items = mutable.ListBuffer.empty[Shape]
  def register(s: Shape): Unit = items += s
}

enum Color:
  case Red, Green

type Name = String

def describe(s: Shape): String = s match
  case Circle(r) => s"circle of radius $r"
  case _         => "something else"

@main def run(): Unit =
  // Start here.
  val total = 42
  try Registry.register(Circle(1.0))
  catch case e: Exception => throw e
  println(describe(Circle(2.0)))
