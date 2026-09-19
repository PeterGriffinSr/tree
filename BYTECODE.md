# constants / stack
```
LOAD_CONST   idx        // push constant pool double/string
LOAD_LOCAL   slot
STORE_LOCAL  slot
POP
```

# arithmetic / comparison (operate on unboxed doubles post-NaN-check)
```
ADD, SUB, MUL, DIV, MOD, NEG
CMP_EQ, CMP_LT
```

# tuple / record construction
```
MAKE_TUPLE   n                 // pop n values, alloc ObjTuple, positional
MAKE_RECORD  shape_id, n       // pop n values, alloc ObjTuple with interned Shape*
GET_FIELD_IDX  slot
GET_FIELD_NAME name_id         // + inline cache
```

# pattern-match primitives (each: fail -> jump to next clause)
```
MATCH_ARITY_EQ    n,   fail_target
MATCH_ARITY_ATLEAST n, fail_target   // for "_" tail on named patterns
MATCH_EQ_CONST    const_idx, fail_target
MATCH_HAS_FIELD   name_id, fail_target
BIND_FIELD_IDX    slot         // no fail; just projects+stores into a local
BIND_FIELD_NAME   name_id
```

# control flow
```
JMP target
JMP_IF_FALSE target
```

# closures / calls
```
MAKE_CLOSURE proto_id, n_captured   // pops n captured values
CALL         argc
TAILCALL     argc
RETURN
```