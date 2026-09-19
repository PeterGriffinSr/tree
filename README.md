# Tree

[![Cpp Standard](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.wikipedia.org/wiki/C%2B%2B20)
[![Tests status](https://img.shields.io/github/actions/workflow/status/TreeLanguage/Tree/ci.yml?branch=main&label=test)](https://github.com/TreeLanguage/Tree/actions/workflows/ci.yml)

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