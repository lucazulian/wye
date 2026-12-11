using System;

namespace Demo;

/// <summary>A greeter.</summary>
public class Greeter
{
    private const int Max = 3;
    public string Name { get; set; }

    public Greeter(string name)
    {
        Name = name;
    }

    public void Greet(string who)
    {
        Console.WriteLine($"Hello {who}");
    }
}

public enum Color { Red, Green }

public record Point(int X, int Y);

interface IShape
{
    double Area();
}
