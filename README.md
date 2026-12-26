# erode

`erode` is a small experimental programming language built as a learning project focused on compiler construction, language design, and Rust internals.

The primary goal of erode is to explore how modern language features work under the hood—especially ownership, borrowing, and lifetimes—by implementing a custom borrow checker inspired by Rust’s model.

## Goals

- Learn compiler and language implementation from the ground up
- Explore parsing, type checking, and intermediate representations
- Implement a custom ownership and borrow checking system
- Gain deeper understanding of Rust’s internals by re-implementing key ideas in C++

## Status

This project is **early-stage and experimental**. Expect frequent breaking changes, incomplete features, and rough edges.

## Implementation

- Written in **C++**
- Custom lexer, parser, and type system
- Hand-rolled borrow checker
- LLVM for code generation, plus a small runtime written in C

## Motivation

Rust’s safety guarantees are powerful but complex. Building erode is a way to learn by rebuilding: understanding not just how a borrow checker is used, but how one is designed, implemented, and reasoned about.

## Build
Inside build/ directory, run

```bash
cmake ..
make
./erode
```

## Usage

```bash
./erode <input_file> <mode>

where <mode> can be one of the following:

- test-lexer // Tests the lexer
- test-parser // Tests the parser
- test-semantics // Tests the semantic analyzer
- test-borrow // Tests the borrow checker
- codegen // dumps the IR representation of the code
- output // gives the actual output (.ll) file
- full // Runs the full pipeline
```

Furthermore to run the output file, you can use the following command:

```bash
clang <output_file> ../runtime/runtime.c -o <output_executable> -pthread
./<output_executable>
```

The runtime holds the code behind strings, arrays, threads and the builtin functions, so it always has to be linked in.

To run the tests (after building):

```bash
./tests/run_tests.sh
```

## Syntax

Functions are defined using the `def` keyword.

```erode
def function_name(type1 param1, type2 param2, ... typeN paramN) -> return_type {
    // function body
}
```

Control flow statements are defined same as their generic implementations

```erode
    if (condition) {
        // Code
    } else if (condition) {
        // Code
    } else {
        // Code
    }

    for (init; condition; post) {
        // Code
    }

    while (condition) {
        // Code
    }
```

`break` and `continue` work inside loops, and comments start with `#`.

Variable declarations are done using type declarations. The supported types are :

```erode
int x = 5;
char c = 'a';
bool b = true;
float f = 3.14;
string s = "hello";
int[] a = [1, 2, 3];
thread t = spawn work();
```

There are no implicit conversions, use `to_int`, `to_float` and `to_string`. Variables outside of functions are allowed too, but they are read-only and need a literal value.

## Ownership

Strings, arrays and threads live on the heap and have exactly one owner. Assigning them, passing them to a function or returning them moves them, and the old variable can't be used anymore:

```erode
string a = "hello";
string b = a;
println(a); # Borrow Error: Use of moved variable a
```

When the owner goes out of scope the memory is freed. There is no garbage collector and nothing to free by hand. If you really need a second copy, ask for it with `clone(a)`.

Simple types (int, float, bool, char) are just copied.

## Borrowing

To use a value without taking it, borrow it. `&` gives a shared reference and `&mut` gives one that can change the value:

```erode
def add_name(&mut string text, &string name) {
    *text += *name;
}

def main() -> int {
    string text = "hello ";
    string name = "bob";
    add_name(&mut text, &name);
    println(text);
    return 0;
}
```

The rules are the same as in Rust:

- Any number of shared references, or one mutable reference, but not both
- A borrowed value can't be moved or changed
- A reference can't outlive the thing it points to

A borrow ends at the last use of the reference, not at the end of the block:

```erode
int[] numbers = [1, 2, 3];
&int first = &numbers[0];
push(&mut numbers, 4); # fine if first is never used again
println(first);        # but with this line the push is an error
```

## Lifetimes

A function that returns a reference has to say where it came from. With one reference parameter it's obvious, with more you have to write it down:

```erode
def longest(&'a string x, &'a string y) -> &'a string {
    if (len(x) > len(y)) {
        return x;
    }
    return y;
}
```

## Threads

`spawn` runs a function on a new thread and `join` waits for it and returns its result. Arguments are moved into the thread and references are not allowed, so two threads can never touch the same data. A thread nobody joins is joined when its variable goes out of scope.

```erode
thread t = spawn sum(0, 100);
println(join(t));
```

## Builtin functions

| Function | What it does |
|---|---|
| `print(x)`, `println(x)` | prints any simple type or string |
| `input()` | reads a line |
| `len(x)` | length of a string or array |
| `clone(x)` | copies a string or array |
| `push(&mut a, x)`, `pop(&mut a)` | adds or removes the last element |
| `to_string(x)`, `to_int(x)`, `to_float(x)` | conversions |
| `join(t)` | waits for a thread |

C functions can be used with `extern`, for example `extern int puts(&string s);`.

## How the borrow checker works

It lives in `borrow/` and runs after the semantic analyzer, in two passes over each function:

1. Number every expression in the order it runs, and remember the last use of each variable.
2. Walk through the function again and track for each variable if it is valid, moved or uninitialized, and what each reference borrows (its loans). Every use is checked against the loans of references that are still needed later.

Branches are checked separately and then merged, so a variable moved in only one branch counts as moved. Loops are repeated until nothing changes, which is how moving something twice in a loop gets caught.

## What it can't do (yet)

- No structs, so no references inside other types
- Arrays only hold int, float, bool and char
- Threads can't talk to each other, they only return an int at the end
- The checker is stricter than Rust in some loops. If a reference is used anywhere in a loop, it counts as used until the loop ends

## Done so far

- Control flow (DONE WITH THIS YEPPIE!)
- Code generation
- Standard Library (a small one)
- Memory management
- Ownership
- Borrowing
- Lifetimes
- Threading

## License

MIT
