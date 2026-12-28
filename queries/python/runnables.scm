; Tests pytest finds: test functions at the top of a module, Test classes and their test
; methods. Each runs by its pytest id and reports in JUnit XML; debugpy debugs it. {python}
; is the project's interpreter (documentation/python.md). With coverage, pytest-cov writes an
; LCOV report to {coverage}.
((module
   (function_definition
     name: (identifier) @name) @item)
 (#match? @name "^test")
 (#set! run.command "{python} -m pytest {file}::{name} --junitxml={junit}")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! debug.config "{\"label\": \"{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{name}\"], \"cwd\": \"{dir}\"}"))

((module
   (decorated_definition
     definition: (function_definition
       name: (identifier) @name)) @item)
 (#match? @name "^test")
 (#set! run.command "{python} -m pytest {file}::{name} --junitxml={junit}")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! debug.config "{\"label\": \"{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{name}\"], \"cwd\": \"{dir}\"}"))

((module
   (class_definition
     name: (identifier) @name) @item)
 (#match? @name "^Test")
 (#set! run.command "{python} -m pytest {file}::{name} --junitxml={junit}")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! debug.config "{\"label\": \"{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{name}\"], \"cwd\": \"{dir}\"}"))

((class_definition
   name: (identifier) @parent
   body: (block
     (function_definition
       name: (identifier) @name) @item))
 (#match? @parent "^Test")
 (#match? @name "^test")
 (#set! run.command "{python} -m pytest {file}::{parent}::{name} --junitxml={junit}")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{parent}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! debug.config "{\"label\": \"{parent}.{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{parent}::{name}\"], \"cwd\": \"{dir}\"}"))

((class_definition
   name: (identifier) @parent
   body: (block
     (decorated_definition
       definition: (function_definition
         name: (identifier) @name)) @item))
 (#match? @parent "^Test")
 (#match? @name "^test")
 (#set! run.command "{python} -m pytest {file}::{parent}::{name} --junitxml={junit}")
 (#set! run.coverage "{python} -m pytest --cov --cov-branch --cov-report=lcov:{coverage} {file}::{parent}::{name} --junitxml={junit}")
 (#set! run.results "junit")
 (#set! debug.config "{\"label\": \"{parent}.{name}\", \"adapter\": \"debugpy\", \"module\": \"pytest\", \"args\": [\"{file}::{parent}::{name}\"], \"cwd\": \"{dir}\"}"))

; A script's entry point: if __name__ == "__main__":
((module
   (if_statement
     condition: (comparison_operator
       (identifier) @name
       (string))) @item)
 (#eq? @name "__name__")
 (#set! run.command "{python} {file}")
 (#set! debug.config "{\"label\": \"{file}\", \"adapter\": \"debugpy\", \"program\": \"{path}\", \"cwd\": \"{dir}\"}"))
