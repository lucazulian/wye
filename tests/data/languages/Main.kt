package demo

import kotlin.math.sqrt

/** A point. */
data class Point(val x: Int, val y: Int)

object Registry {
    val items = mutableListOf<String>()
}

typealias Name = String

fun norm(p: Point): Double {
    return sqrt((p.x * p.x + p.y * p.y).toDouble())
}

val answer = 42

fun main() {
    when (answer) {
        42 -> println("yes")
        else -> println("no")
    }
}
