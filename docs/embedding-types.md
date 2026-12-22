# Types for the host

For whoever embeds Nox: how an application gives scripts objects and types of its own.
[Embedding Nox](embedding.md) is the page to read first, and [The C API](api.md) lists every name.

## Parents

`nox_set_parent` gives a map a parent.
Reading a key the map does not have goes on to the parent, and to the parent of that.
Assignments always go to the map itself, and `#`, iteration and printing only see its own keys.

Many objects can share their functions this way: `enemy->hit(1)` finds `hit` in the parent and passes `enemy`.
`nox_get_parent` reads it back.
A parent cannot be its own ancestor, and a chain is at most 64 long, however it is put together.
Scripts do not set parents themselves: they declare classes, which are built on this.

## Classes and objects

To the host a class and an object of one are maps (`NOX_TYPE_MAP`).
Calling a class with `nox_call` makes an object.
`nox_get_field` reads its fields and the functions of its class.
`nox_set_field` assigns a field the class declares and refuses any other.
Neither takes a new parent.

## Methods of built-in types

`value->name(...)` on a string, a list, a number or a plain map looks `name` up in a module.
It is the module registered (`nox_register_module`) as `string`, `list`, `math` or `map`.
`nox_open_libs` registers those.
A host that registers its own module under one of the names gives that type its methods.

## Userdata

`nox_new_userdata` wraps C memory with a type tag and a finalizer the collector runs.

### Functions of a type

`nox_set_userdata_fields` gives every userdata of a tag a map to read from, so a type’s functions travel with its values.
Once the map holds `move`, a script writes `sprite->move(1, 0)`, short for `sprite.move(sprite, 1, 0)`, instead of calling a global `sprite_move`.
The map is shared by the type, and scripts can’t assign to it through a userdata.
It can have a parent of its own, which is how one userdata type inherits from another.

### Fields of a value

What each userdata holds by itself, like the position of a sprite, goes through two functions of the type, given to `nox_set_userdata_access`.
`get(userdata, key)` is called when a script reads a field the shared map doesn’t have.
`set(userdata, key, value)` is called when it assigns one, so `sprite.x += 1` reads and writes the C struct.
They are ordinary native functions and raise ordinary errors, for a name they don’t know for instance.

### Operators

A function the shared map holds under the name of an operator gives that operator a meaning for the type.
A [class](language.md#classes) does it the same way.
With `+` there, `position + speed` adds two vectors written in C.
The names are `+`, `-`, `*`, `/`, `<`, `<=`, `==` and `unary -`.

The type of the left operand is asked.
The right one is asked when the left is a number and the sign is one of `+ - * /`.
The operands come in the order they were written.
`==` is asked only about two userdata of the same tag.
A type with `<` but no `<=` gets `a <= b` as `a < b or a == b`.

Such a function takes more than one kind of value, which is what `nox_test_userdata` is for.
It gives the memory of a userdata of a tag, or `NULL` without raising anything.

### Snapshots

Three more names in the shared map let a userdata join a snapshot of the whole program.

| Name | What it gives |
| --- | --- |
| `clone(userdata)` | The copy the global `clone` uses. |
| `save(userdata)` | Plain data (numbers, strings, lists, maps) that `serial.encode` writes for it. |
| `load(data)` | A userdata made from that data again, for `serial.decode`. |

## Fibers

`nox_new_fiber` makes a fiber from a script function.
`nox_call` resumes it with at most one argument; the result is what it yielded or returned.
`nox_fiber_done` tells whether it has finished.
A game can keep a fiber per entity and resume each one every frame.

A C function suspends the fiber it was called in with `return nox_yield(vm);`.
The value on top of the stack is yielded.
The value the fiber is resumed with becomes the result of the call in the script.
That is how a host writes functions that wait.
`wait(2)` yields the two seconds to the host, which resumes the fiber when they have passed.

It only works in a function a script in a fiber called directly, and is an error of kind `fiber` anywhere else.
