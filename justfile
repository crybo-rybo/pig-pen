set shell := ["bash", "-euo", "pipefail", "-c"]

default: build

configure profile="dev":
    cmake --preset {{quote(profile)}}

build profile="dev": (configure profile)
    cmake --build --preset {{quote(profile)}}

test profile="dev": (build profile)
    ctest --preset {{quote(profile)}}

[positional-arguments]
run profile="dev" *args: (configure profile)
    cmake --build --preset {{quote(profile)}} --target pig-pen
    ./build/"$1"/pig-pen "${@:2}"

[positional-arguments]
run-headless profile="dev" *args: (configure profile)
    cmake --build --preset {{quote(profile)}} --target pig-pen-headless
    ./build/"$1"/pig-pen-headless "${@:2}"

# Same pinned versions as .github/workflows/ci.yml.
clang_format := "uvx clang-format@22.1.8"
ruff := "uvx ruff@0.16.1"

# The compilers for `ci`: CC and CXX when set. Else gcc and g++ (GCC 16.2 or
# later, as in the gcc:16.2.0 CI image; Homebrew GCC 16 on macOS).
ci_cc := env("CC", if os() == "macos" { "gcc-16" } else { "gcc" })
ci_cxx := env("CXX", if os() == "macos" { "g++-16" } else { "g++" })

fmt:
    git ls-files '*.cpp' '*.hpp' | xargs {{clang_format}} -i
    {{ruff}} format tests

fmt-check:
    git ls-files '*.cpp' '*.hpp' | xargs {{clang_format}} --dry-run --Werror
    {{ruff}} format --check tests

lint:
    {{ruff}} check tests

# Everything GitHub runs on a PR. Reuses fetched deps in build/<preset>/.
ci: fmt-check lint (ci-build-test "dev") (ci-build-test "release") (ci-build-test "headless")

[private]
ci-build-test profile:
    CC={{ci_cc}} CXX={{ci_cxx}} cmake --preset {{quote(profile)}} --fresh
    cmake --build --preset {{quote(profile)}}
    ctest --preset {{quote(profile)}}
