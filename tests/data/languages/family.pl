% Family relations.
:- module(family, [parent/2]).
:- use_module(library(lists)).

parent(tom, bob).
parent(bob, ann).

/* A block
   comment. */
grandparent(X, Z) :-
    parent(X, Y),
    parent(Y, Z).

count([], 0) :- !.
count([_|T], N) :- count(T, M), N is M + 1.

greet :- format("Hello ~w~n", [world]).
