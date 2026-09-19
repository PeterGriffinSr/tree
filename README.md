# Tree

[![Build status](https://img.shields.io/github/actions/workflow/status/TreeLanguage/Tree/ci.yml?branch=OCaml&label=Build)](https://github.com/TreeLanguage/Tree/actions/workflows/ci.yml)

## Building from source

### Prerequisites

- An OCaml compiler
- Dune (>= 3.22)

### Build

```sh
dune build
```

### Install

```sh
cmake --install build
```

You can customize the install location with `--prefix`:

```sh
dune install --prefix /usr/local
```