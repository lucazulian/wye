package demo;

import java.util.List;

/** A greeter. */
public class Main {
    private static final int MAX = 3;
    private String name;

    public Main(String name) {
        this.name = name;
    }

    public void greet(List<String> who) {
        for (String w : who) {
            System.out.println("Hello " + w);
        }
    }

    enum Color { RED, GREEN }

    record Point(int x, int y) {}
}

interface Shape {
    double area();
}
