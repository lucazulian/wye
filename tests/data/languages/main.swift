import Foundation

/// A shape.
protocol Shape {
    func area() -> Double
}

struct Circle: Shape {
    let radius: Double
    var label = "circle"

    init(radius: Double) {
        self.radius = radius
    }

    func area() -> Double {
        return Double.pi * radius * radius
    }
}

enum Color {
    case red, green
}

class Box {
    var items: [Int] = []
}

typealias Name = String

func greet(_ name: String) {
    print("Hello \(name)")
}
