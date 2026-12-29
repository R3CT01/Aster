# The Aster language

Aster is a small, embeddable scripting language. A host (a game, an editor, a tool) compiles
script source into an immutable program, creates a runtime state for it, and calls the program's
callback phases. The language knows nothing about the host: everything a script can reach beyond
its own code comes in through the host interface (`docs/host-api.md`).

This is the language reference. For the embedding API see `docs/host-api.md` (C) and
`docs/cpp-api.md` (C++), for the command line `docs/cli.md`, and for packages `docs/packages.md`.

## Contents

1. [A first script](#a-first-script)
2. [Lexical structure](#lexical-structure)
3. [Values and types](#values-and-types)
4. [Declarations](#declarations)
5. [Expressions](#expressions)
6. [Statements](#statements)
7. [Callbacks](#callbacks)
8. [The animation state machine](#the-animation-state-machine)
9. [Imports and modules](#imports-and-modules)
10. [Math](#math)
11. [Classes, structs and interfaces](#classes-structs-and-interfaces)
12. [Namespaces](#namespaces)
13. [Limits and errors](#limits-and-errors)
14. [A complete example](#a-complete-example)

## A first script

```text
include Camera;
expose object target;

expose float distance = 3.5;
expose float height = 2.1;

on_start {
    Camera.target = target;
    Camera.distance = distance;
    Camera.height = height;
}

on_update(deltaTime) {
    distance += deltaTime * 0.5;
    Camera.distance = distance;
}
```

## Lexical structure

### Comments

```text
// a line comment
/* a block comment,
   possibly over several lines */
```

### Identifiers

A name is a letter or `_`, then letters, digits or `_`. Names are case-sensitive. A keyword can
be reused as a name only where the grammar allows it (declaration names, for example).

### Reserved words

```text
public private class interface struct enum namespace const
return include expose state transition
if else while for break continue switch case default
this super assert
on_start on_update on_enter on_exit on_event deltaTime
true false
log warning error set_slider timer timerFinished
```

Other words are contextual: `from`, `as`, `when`, `fade`, `in`, `new`, `locomotion`, `any`,
`vec`, `Math`.

### Numbers

Decimal literals: `1`, `2.5`, `.5`, `1e-3`. There is no integer literal type - a number is a
float; `int` is a declaration type that truncates on store.

### Strings

Double quoted: `"text"`. Escapes: `\n`, `\"` and `\\`. String values are interned: equal text is
one value and `==` compares the text.

## Values and types

| Type word | Value |
| --- | --- |
| `float` | a number (the default type) |
| `int` | a number, truncated when stored |
| `bool` | `true` or `false` (1 or 0); anything stored in one becomes 1 (not 0) or 0 |
| `string` | text (interned) |
| `vec` | a 3D vector: `vec(x, y, z)` |
| `group` | a list of values |
| `object` | a scene object reference (its persistent id as text) |
| `clip` | an animation clip field - only for `expose` |
| a class or interface name | an instance (`Box b = new Box();`) |

Every value is one slot at runtime. Numbers are plain floats; strings, vectors, groups and class
instances are handles encoded as NaN-tagged floats over heaps in the runtime state. This is what
lets any value be passed, returned, aliased or stored in a group.

- `==` / `!=`: numbers compare by value, strings by text, structs field by field, class instances
  by identity.
- Arithmetic is float arithmetic (`int` only truncates on store).
- A condition is any expression: a number is true when it is not 0, so `if (open)`, `if (!open)`
  and `if (speed)` work. Text, vectors, groups and instances are neither true nor false - using one
  as a condition is a runtime error (compare it: `if (name != "")`).
- Comparisons, `!`, `&&` and `||` give 1 or 0, and can be stored, passed and returned like any
  number: `bool near = distance < 2;`. There is no separate runtime type: `log(near)` prints 1 or 0.

## Declarations

### Members

```text
float speed = 1;            // a script member, private by default
public float speed = 1;     // public: importable by other scripts
private float hidden;       // private (the default)
vec direction = vec(0, 1, 0);
```

Members are declared at the top level with a type and a name; the initializer is a full
expression and runs once, in declaration order, when the host initializes fields. Members are
public or private; `public` is what other scripts can import.

### Functions and methods

```text
blend(float target, float seconds) {
    weight = target;
    fade = seconds;
    return weight;
}

public float speedOf(Box box) {
    return box.speed;
}
```

Parameters are declared with a type (`float x, int y, Box b`), separated by commas, up to 8 per
function. Calls to local functions check the argument count at compile time. `return` ends the
call: `return;` returns nothing, `return expression;` a value.

### Locals

```text
on_update(deltaTime) {
    float t = deltaTime * 2;
    if (t > 1) {
        vec offset = vec(0, t, 0);
        position = position + offset;
    }
}
```

Locals are declared with a type inside a callback or function, are block scoped, shadow members
and parameters of the same name, and are re-initialized every time the block runs.

### Instances

```text
Box crate = new Box();
on_update(deltaTime) {
    crate.speed = crate.speed + deltaTime;
    float opened = crate.open(1);
}
```

A class instance is declared as `Class name = new Class();`. At the top level it lives for the
whole run; inside a callback or function it is block scoped. `instance.field` and
`instance.method(args)` reach its members; `this` is the instance inside a method.

### Exposed fields

```text
expose float amount = 5;
expose bool collide = true;
expose string key = "Q";
expose object target;
expose clip idle;
expose Ui.Text title;     // with include Ui: an object of the host (see Objects a module offers)
```

Exposed fields are what the host shows and sets (the Inspector in an editor). `float` may have a
numeric default, `bool` `true` or `false`, and `string` a quoted one; `object` and `clip` may not. They are declared at the
top level. Exposed object fields read as values (their id text) and can be stored back; exposed
float, bool and string fields are assignable.

`expose public bool combatMode = false;` (or `public expose`) also lets other scripts import the
field, to read and to set. Only `float` and `bool` fields can be public; the others are private.

### Constants and enums

```text
const float WALK = 1.7;
const float RUN = WALK * 2;        // any expression, worked out once
const string NAME = "Thomas";
const LIMIT = 10;                  // the type can be left out: it is the value's
public const LIVES = 3;            // other scripts can read it, not set it

on_update(deltaTime) {
    const float step = RUN * deltaTime;   // a local: worked out each time the block runs
}

enum Cue { Wave, Lower = 5, Crash }   // Wave = 0, Lower = 5, Crash = 6

if (value == Cue.Wave) { ... }
```

A `const` variable gets its value where it is declared and never changes: `=`, `+=`, `++` and the like on one are
errors when the script is checked. It can be a member, a local, a class's field (`const float Space = 44;`, read as
`Input.Space`), a namespace's, or `for (const float v in list)`. Another script can read a `public const`; setting it is
an error.

What it holds is locked too. `UP.x = 1;`, `LIST[0] = 1;`, `LIST.add(1);` and a field of a constant struct are errors,
also through another name (`vec v = UP; v.x = 1;` stops the script; `vec v = UP + vec(1, 0, 0);` is a new vector). A
constant made from a variable gets a copy, so the variable stays free. A constant class instance
(`const Door door = new Door();`) is always the same door, and its fields can change.

`expose` and `const` do not go together: the Inspector sets an exposed field. An enum value is read as `Name.Member`
and is constant as well.

### Namespaces

```text
namespace hud {
    float version = 2;
    public class Panel {
        float alpha = 1;
        fade(float amount) { alpha = alpha - amount; return alpha; }
    }
}
hud.Panel panel = new hud.Panel();
panel.fade(0.25);
float v = hud.version;
```

Namespaces group definitions under a dotted name (`mygame.hud`, nested namespaces allowed,
reopening merges). A namespace body holds definitions only - no callbacks, states, expose
declarations or instances.

## Expressions

From tighter to looser:

| Level | Operators / forms |
| --- | --- |
| primary | number, string, `true`, `false`, name, `( expression )`, `vec(...)`, `group(...)`, call `f(args)`, index `v[i]` |
| member | `a.b`, `a.b(args)` |
| unary | `-a`, `!a` |
| multiplicative | `a * b`, `a / b` |
| additive | `a + b`, `a - b` |
| comparison | `a == b`, `a != b`, `a < b`, `a > b`, `a <= b`, `a >= b` |
| conjunction | `a && b` (short circuit) |
| disjunction | `a \|\| b` (short circuit) |

`+` also concatenates strings and adds vectors; `-` subtracts vectors; `*` / `/` scale vectors
by numbers. All of these work in any expression, not only in conditions. One comparison does not
follow another: write `a < b && b < c`, not `a < b < c`.

Special value operations:

- `v.x`, `v.y`, `v.z` read and write a vector's components; `v.length` is its length.
- `s.length` is a string's length in bytes; `s[i]` is a one-character string.
- `g.length`, `g[i]` (read and write), `g.add(value)`, `g.remove(i)`, `g.insert(i, value)`,
  `g.contains(value)` for groups.
- `Math` is the language's built-in namespace (see [Math](#math)).

## Statements

```text
x = 1;              // assignment to a declared name (member, local, parameter, property)
x += 2; x -= 2; x *= 2; x /= 2;
x++; x--;

if (x > 1) { ... } else if (x == 1) { ... } else { ... }

while (x < 10) { x = x + 1; }
for (float i = 0; i < 10; i = i + 1) { ... }
for (float value in group) { ... }
break; continue;    // the innermost loop

switch (value) {
    case Cue.Wave { ... }
    case 3 { ... }
    default { ... }
}

return expression;  // or return;
assert(x > 0);      // stops the callback with "Assertion failed: ..." when false
log("value " + x); warning("..."); error("...");
timer("wait", 0.5);
if (timerFinished("wait") == 1) { ... }
set_slider("Animation.speed", 2);
f(1, 2);            // a function / method call as a statement
```

Notes:

- Assignment requires a declared name; assigning to an undeclared name is a compile error.
- Braces are required after `if` / `else` / `while` / `for` - there are no single-statement bodies.
- `return` belongs to functions and methods, not callbacks.
- `switch` has no fallthrough: each case is a block, the value is evaluated once, and case labels
  are expressions (so enum values work).
- `timer("name", seconds)` starts or restarts a named timer; `timerFinished("name")` reads 1 once
  when it has ended (then the timer is gone) and 0 before. The host ages timers once per frame.
- Top-level statements (outside any callback) compile into the start phase.

## Exception handling

```text
try {
    file.readText("save.txt");
} catch (message) {
    log("could not read the save: " + message);
}

throw "something went wrong";
```

- `try { ... } catch (name) { ... }` runs the block; if anything inside fails, the block stops, the
  stack unwinds to the try, and `name` (a string local) holds the error message.
- What is caught: `throw`, `assert`, runtime errors (division by zero, an undeclared read, a bad
  property), host-function failures, and errors from functions called inside the block.
- Exactly one `catch`, no `finally` yet. A caught error is handled: it is not reported to the
  host's log. An uncaught one stops the callback as before.
- `throw expression;` raises the expression's text. A `throw` in a catch block propagates outward.
- `break` / `continue` out of a try close its handler; `return` leaves the function (and its
  handlers) behind.

## Callbacks

The host drives a script through callback phases:

| Callback | Phase | Runs |
| --- | --- | --- |
| `on_start { ... }` | start | once when the script starts (with top-level statements) |
| `on_update(deltaTime) { ... }` | update | once per frame |
| `on_enter { ... }` | enter | when the object enters a trigger |
| `on_exit { ... }` | exit | when the object leaves a trigger |
| `on_event(value) { ... }` or `on_event(value, extra) { ... }` | event | when an animation marker / event fires |

Callbacks are declared only at the top level. The host decides whether and when each runs
(`asterExecute` and friends, `docs/host-api.md`).

### The entry point

A script may declare an entry function instead:

```text
include io;

public entry(group args) {
    io.println("arguments: " + args.length);
}
```

`entry()` or `entry(group args)` is the command line's `main`: it receives the arguments given
after the script file. It is a host convention, not a keyword - a host chooses whether to call it
(`asterCallEntry`), and the `aster` CLI runs it instead of the start phase. `public` is required
for it to parse as a declaration.

## The animation state machine

```text
state Idle = locomotion;    // the Idle / Walk blend
state Run = run;            // plays the clip field `run`
transition any -> Run when (speed > 2) fade 0.25;
transition Run -> Idle when (speed <= 2);
```

- `state Name = clipField;` or `state Name = locomotion;` declares a state, at the top level.
  The first state is the entry state (where Play starts).
- `transition From -> To when (condition) [fade seconds];` moves between states, also at the top
  level. `From` may be `any` (from every state). States must be declared before they are used in
  a transition.
- The host runs the state machine once per frame after `on_update`; the first state is entered
  immediately, then the first transition whose condition holds is taken. A transition's `fade`
  is the cross-fade time for the clips.

## Imports and modules

```text
include Camera;                       // a host module
include health as hp;                 // another script: its public members as `hp`
include health.heal as heal;           // one public member
include health from player as hp;      // a script attached to an exposed object field
include mygame.hud as hud;             // a package / static module by dotted name
```

- Including a module gives access to its properties (`Camera.target`, `Ui.lantern`, ...).
- Including a script imports its public members under an alias; imported functions share values
  through public members.
- A name is resolved by the host as a static module (an installed package) when it provides one; otherwise it
  stays a runtime script import.
- A package's definitions are reached under its alias. Its class of the package's own name is the alias
  itself: after `include Input;` the class `Input` of the package `input` is `Input`, not `Input.Input`.

The modules a host offers are its business: a pure Aster host has none, and `include Camera;`
is then an error.

### Host functions

A host may also offer functions on its modules, called as `Module.function(arguments...)`:

```text
include io;
include file;

on_start {
    io.println("hello");
    file.writeText("save.txt", "hello");
}
```

They are the host's own code (the C ABI call hook), checked at compile time against what the host
declared. The Aster standard library ships `io`, `file`, `os` and `time`:

| Module | Functions |
| --- | --- |
| `io` | `print(value)`, `println(value)`, `eprintln(value)` |
| `file` | `readText(path)`, `writeText(path, text)`, `exists(path)`, `remove(path)` |
| `os` | `cwd()`, `env(name)`, `argument(index)`, `argumentCount()`, `exit(code)` |
| `time` | `now()`, `sleep(seconds)` |

Only numbers, strings and object references can be passed to a host function.

### Objects a module offers

A module can have classes of its own. Their objects are made with `new`, some with values, and belong to the
host: setting a field or calling a method reaches it at once.

```text
include Ui;
Ui.Text hint = new Ui.Text("Press E");

on_start { hint.size = 40; hint.show(); }
on_update(deltaTime) { hint.x += 20 * deltaTime; }
```

- `Ui.Text` is used like any class name: for a member, a local or a parameter (`float grow(Ui.Text text)`).
  Another name for the same object is the same object, and `==` says so.
- A module can also have an object that is always there (`Ui.title.show();`): it is not made, and its name
  cannot be given another object.
- A field or method the class does not have, and writing one that is read-only, are errors when the script is
  checked. What the host refuses at run time (a removed object, a wrong value) is an error `catch` can take.
- These classes cannot be a parent class.
- `expose Ui.Text title;` is a field for one that already exists: it is chosen in the editor, and used like one the
  script made. Nothing chosen is false in a condition (`if (title) { title.show(); }`), and using it is an error.

## Math

`Math` is built in:

```text
Math.abs(x)   Math.min(a, b)   Math.max(a, b)   Math.clamp(x, lo, hi)
Math.lerp(a, b, t)             Math.floor(x)    Math.ceil(x)   Math.round(x)
Math.sqrt(x)  Math.sin(x)      Math.cos(x)      Math.tan(x)    Math.atan2(y, x)
Math.pow(a, b) Math.mod(a, b)  Math.sign(x)     Math.random()  Math.pi
```

## Classes, structs and interfaces

```text
class Entity {
    float health = 100;
    hurt(float amount) {
        health = health - amount;
        return health;
    }
}

class Enemy : Entity {
    float health = 50;              // overrides the parent default
    hurt(float amount) {           // overrides the method
        return super.hurt(amount * 2);
    }
}

interface Damageable {
    hurt(float amount);
}

class Boss : Enemy, Damageable { }  // one parent, then interfaces

Boss boss = new Boss();
Damageable target = boss;          // interface-typed
target.hurt(10);                   // dispatched to Boss
```

- A class's fields and methods are reached through an instance, or on the class itself: `Entity.count` is one
  value for the whole script, and `Entity.method(...)` runs without an instance (so it cannot use `this` or
  the instance's fields).
- `class Child : Parent` inherits fields and methods; `super.method(...)` calls the parent's.
- `interface Name { method(float arg); }` declares a contract; a class lists interfaces after
  its parent, conformance is checked when the class ends, and interface-typed values dispatch to
  the instance's class. `new Interface()` is rejected.
- `struct Name { ... }` is a class whose values copy when stored or passed and whose `==`
  compares fields (plain classes keep reference semantics).
- Instances have no `delete` and are not garbage collected: they live until the run stops.

## Namespaces

See [Declarations](#declarations). Names are qualified with `.`, like module and member names.

## Limits and errors

- Every callback execution has an instruction limit (100000 by default), so a runaway loop stops
  with an error instead of hanging the host.
- Compile errors carry a message and a line; the host reports them (the CLI prints
  `path:line: error: message`).
- Runtime errors (a failed assertion, a missing import target, a bad host property) stop the
  current callback with a message.
- Reserved words cannot be used as names where a name is expected.

## Common mistakes

| Written | Why it fails | Instead |
| --- | --- | --- |
| `if (name) { ... }` with text | text is neither true nor false | `if (name != "") { ... }` |
| `if (x > 0) y = 1;` | braces are required | `if (x > 0) { y = 1; }` |
| `return;` in a callback | `return` belongs to functions | let the callback end |
| `transition ...;` inside `on_update` | states and transitions are top-level declarations | put them at the top level |
| `speed = 1;` with no declaration | assignment needs a declared name | `float speed = 1;` (member) or a local |
| `expose float x = 1 + 2;` | an exposed default is a numeric literal | `expose float x = 3;` |
| `Cue.Wave = 1;` | enum members are read-only | assign the variable that compares to it |

## A complete example

```text
include Animation;
include Ui;

expose float speed = 2;
expose clip walk;
expose object player;

state Idle = locomotion;
state Walking = walk;
transition any -> Walking when (speed > 3) fade 0.25;

float elapsed = 0;

public float blink(float times) {
    float i = 0;
    while (i < times) {
        Ui.lantern = 1;
        timer("blink", 0.2);
        i += 1;
    }
    return i;
}

on_start {
    Animation.walk = walk;
    log("ready, player is " + player);
}

on_update(deltaTime) {
    elapsed += deltaTime;
    if (timerFinished("blink") == 1) { Ui.lantern = 0; }
    if (elapsed > 10) { speed = 4; }
    else { speed = 2; }
}

on_event(value) {
    if (value == 1) { blink(3); }
}
```
