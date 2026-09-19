(lang dune 3.22)

(name tree)

(generate_opam_files true)

(source
 (github TreeLanguage/tree))

(authors "Codezz-ops <Codezz-ops@protonmail.com>")

(maintainers "Codezz-ops <Codezz-ops@protonmail.com>")

(license LICENSE)

(documentation https://url/to/documentation)

(package
 (name tree)
 (synopsis "Tree is a tuple-forward programming language")
 (description "Tree is a tuple-forward programming language")
 (depends ocaml ocamllex menhir)
 (tags
  (interpreter tuples)))
