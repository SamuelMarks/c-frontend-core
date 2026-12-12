# c-frontend-core (`cfc`)

![Test Coverage](https://img.shields.io/badge/Test_Coverage-100.0%25-brightgreen) ![Doc Coverage](https://img.shields.io/badge/Doc_Coverage-100.0%25-brightgreen)

`c-frontend-core` (`cfc`) is the strict ANSI C (C89/C90), zero-rendering headless frontend architecture library shared across `c-multiplatform-native` and `c-multiplatform`.

## Highlights

- **Strict ISO C90 (C89)**: Compiles cleanly under `-ansi -pedantic -Wall -Wextra -Werror` on Clang/GCC/MinGW/Cygwin and `/W4 /WX` on MSVC (2005–2026 & Wine) with zero warning suppressions and zero `_CRT_SECURE_NO_WARNINGS`.
- **100% Error Enum Percolation**: Single unified `cfc_error_e` enum returned and percolated by every function and callback, annotated with `CFC_NO_DISCARD` and verified by `c-ci` AST checks.
- **100% Test & Documentation Coverage**: Verified with `greatest.h`, OOM/mutex fault-injection mocks, `gcovr` line/function/branch coverage, and Doxygen (`WARN_AS_ERROR = YES`).

## License

Dual-licensed under either of:

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE))
- MIT License ([LICENSE-MIT](LICENSE-MIT))
