# Building Choreo

## Dependencies

### Requirements for Windows

- [node](https://nodejs.org/en/download/), [pnpm](https://pnpm.io/installation), [Rust](https://www.rust-lang.org/tools/install) (nightly, installed automatically by `rustup` from `rust-toolchain.toml`), [CMake](https://cmake.org/download) ≥ 3.26, [Git](https://git-scm.com/)
- [Visual Studio Community 2022](https://visualstudio.microsoft.com/vs/community/) ≥ 17.13 with C++ programming language selected during installation

### Requirements for macOS

- [node](https://nodejs.org/en/download/), [pnpm](https://pnpm.io/installation), [Rust](https://www.rust-lang.org/tools/install) (nightly, installed automatically by `rustup` from `rust-toolchain.toml`), [CMake](https://cmake.org/download) ≥ 3.26, [Git](https://git-scm.com/)
- Xcode ≥ 16.2 command-line tools via `xcode-select --install`

### Requirements for Linux

- [node](https://nodejs.org/en/download/), [pnpm](https://pnpm.io/installation), [Rust](https://www.rust-lang.org/tools/install) (nightly, installed automatically by `rustup` from `rust-toolchain.toml`), [CMake](https://cmake.org/download) ≥ 3.26, [Git](https://git-scm.com/)
- GCC ≥ 14 via `sudo apt install g++-14`
- Tauri dependencies (see [here](https://v2.tauri.app/start/prerequisites/#linux)).

## Recommended IDE for Tauri

- [VS Code](https://code.visualstudio.com/) + [Tauri](https://marketplace.visualstudio.com/items?itemName=tauri-apps.tauri-vscode) + [rust-analyzer](https://marketplace.visualstudio.com/items?itemName=rust-lang.rust-analyzer)

## Release Build

Install Node.js dependencies.

```console
pnpm install
```

Build an NSIS `.exe` installer on Windows, `.dmg` bundle on macOS, or `.deb` package on Linux.

```console
pnpm build
```

The release build also compiles and bundles the native generator, expression
server, and their WPILib runtime libraries for the selected Tauri target. Linux
builds require a matching native host architecture.

## Development Server

Install Node.js dependencies.

```console
pnpm install
```

Build and stage the native generator, document server, and runtime libraries
before the first development launch and after changing native sources:

```console
node build-native.cjs
```

Start the development server (debug):

```console
pnpm dev
```

Development builds use the staged native executables automatically.
`CHOREO_GENERATOR` and `CHOREO_EXPRESSION_SERVER` may be set to override them.

Start development server (release).

```console
pnpm run tauri dev --release
```

## macOS Cross Compilation

Macs can target either `arm64` or `x86_64`.

Install the desired Rust target.

```console
rustup target install aarch64-apple-darwin  # arm64
rustup target install x86_64-apple-darwin  # x86_64
```

Create `src-tauri/.cargo/config.toml` that contains the target used above.

```toml
[build]
target = "<target>"
```

## Tech Stack

### Application

- [React](https://react.dev/): Frontend UI framework (TypeScript)
- [Vite](https://vitejs.dev/): Frontend build system (TypeScript)
- [Tauri](https://tauri.app/): Desktop application framework and backend (Rust)
- [TrajoptLib](https://github.com/SleipnirGroup/Choreo/tree/main/trajoptlib): Generates trajectories with Sleipnir (C++, Rust)
- [Sleipnir](https://github.com/SleipnirGroup/Sleipnir): Numerical optimizer (C++)

### Formatters/linters

- [eslint](https://eslint.org/): JavaScript/TypeScript linter
- [prettier](https://prettier.io/): JavaScript/TypeScript formatter
- [rustfmt](https://github.com/rust-lang/rustfmt): Rust formatter
- [spotless](https://github.com/diffplug/spotless): Java formatter
- [wpiformat](https://pypi.org/project/wpiformat/): C++ formatter
