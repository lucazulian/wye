module Demo

# A point.
struct Point{T}
    x::T
    y::T
end

abstract type Shape end

function norm(p::Point)
    return sqrt(p.x^2 + p.y^2)
end

macro twice(ex)
    quote
        $(esc(ex)); $(esc(ex))
    end
end

#= block
   comment =#
area(r) = pi * r^2
end
