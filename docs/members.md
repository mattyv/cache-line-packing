[linepack](index.md) / LINEPACK_MEMBERS

# LINEPACK_MEMBERS

Names the members of a record, so that a codec can reach them.

## Declaration

```cpp
#define LINEPACK_MEMBERS(Type, ...)
```

It defines two function templates in the namespace where you write it: `linepack_members`, which reaches the members, and `linepack_member_names`, which gives their names to [`report`](report.md). The codec finds them by argument-dependent lookup.

## Parameters

| Parameter | Meaning |
|---|---|
| `Type` | the record type, written without a comma |
| `...` | one name for each non-static data member |

## Preconditions

- **The macro is the only supported form.** A `linepack_members` function that you write yourself is not checked against the record. One that leaves a member out compiles, and that member is silently lost.
- Write it once for a record, after the record, in the record's own namespace. For a nested record, use the namespace around the outermost class, and write `Outer::Inner` as the type.
- The names are only labels. They bind to the members **in declaration order**, whatever you call them. Columns in [`codec`](codec.md) follow the same order. If you reorder the members, reorder the columns.
- No member and no label may be called `linepack_record` or `linepack_record_type`. The macro uses these names.

## Limits

- A type whose name contains a comma, such as `Pair<int, long>`, cannot be passed to the macro. Give it an alias (`using IntLong = Pair<int, long>;`) and write the macro for the alias in the record's own namespace.
- There is no way to declare all specialisations of a record template at once. Declare each specialisation that you use.
- These are not supported: a record declared inside a function, a private nested record, and the macro written inside a class.

## Errors

All errors are compile errors.

| Mistake | Result |
|---|---|
| too few or too many names | the compiler's structured binding error comes first. Messages after it, such as "declare the record's members with LINEPACK_MEMBERS", are misleading: fix the count |
| a codec for a record with no declaration, or for a class derived from a declared record | "declare the record's members with LINEPACK_MEMBERS" |
| the macro in another namespace than the record's | the same message: the codec does not find the function |
| the macro inside a class | the same message |
| the macro inside a function | error: a template cannot be declared there |
| the macro twice for one record | redefinition of `linepack_members` |
| a bit-field member | error: a reference cannot bind to a bit-field |
| a private nested record | a codec cannot name the type from outside its class. Some compilers accept the macro line itself |

## Notes

A C array member passes the macro but the codec rejects it. Use `std::array`.

## Example

<!-- example: members.cpp -->
```cpp
#include "linepack.h"
#include <cstdio>

namespace game {
struct World {
    struct Particle {
        std::uint16_t x, y;
        std::uint8_t colour;
    };
};
// A nested record is declared in the namespace around the outermost class.
LINEPACK_MEMBERS(World::Particle, x, y, colour)
}

int main() {
    using Particles = linepack::codec<game::World::Particle>;
    std::printf("sizeof %zu, packed %zu bytes per record, %zu per line\n",
                sizeof(game::World::Particle), Particles::report::stride, Particles::per_line);
}
```

Output:

<!-- output: members.cpp -->
```text
sizeof 6, packed 5 bytes per record, 12 per line
```

## See also

[`codec`](codec.md)
