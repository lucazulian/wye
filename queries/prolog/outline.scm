; Each clause by its head's name, so a predicate with several clauses is listed once per clause.
; The grammar reads "Head :- A, B" as "(Head :- A), B": the head is looked for in both shapes.
(clause_term
  (compound_term
    (functional_notation
      name: (atom) @name))) @item

(clause_term
  (compound_term
    infix: (infix_operator
      left: [
        (compound_term
          (functional_notation
            name: (atom) @name))
        (atomic
          (atom) @name)
      ]))) @item

(clause_term
  (compound_term
    left: (compound_term
      infix: (infix_operator
        left: [
          (compound_term
            (functional_notation
              name: (atom) @name))
          (atomic
            (atom) @name)
        ])))) @item
