# Relic

**Relic** — системный C-like язык с zero-overhead фокусом и компилятором `relicc` (написан на C).

Цели проекта:
- C-like синтаксис
- ручная память / C-like модель
- zero overhead (no GC, no VM, no hidden runtime)
- быстрая компиляция (native-first)
- удобный C FFI
- максимальная совместимость (native + C-backend)

## Что уже реализовано

### Компилятор / toolchain
- `relicc check|emit-ir|emit-asm|emit-c|build|run|bind`
- Native backend: **x86_64 SysV (Linux)** (AT&T asm)
- Portable backend: **C codegen** (`--target c`) для максимальной совместимости
- Многофайловая сборка через `import`

### Язык (текущий рабочий срез)
- C-like функции, блоки, `if/while`, `return`, tail-expression
- `mut` (const по умолчанию) + проверки мутабельности
- Типы: `i8/i16/i32/i64/u8/u16/u32/u64/isize/usize/bool/char/void` (базовая поддержка)
- Указатели в синтаксисе/AST: `*T`, `*mut T`, `&x`, `*p`
- `struct` (декларации, литералы, доступ к полям)
- `enum` + `match` (синтаксис/AST; частичный lowering, активно развивается)
- Generics для функций (мономорфизация) + явные type args (`id<i32>(x)`)
- `extern "C"` функции (FFI)
- `import foo.bar;` / `import "path.rl";` (hybrid module system)

## Сборка

```bash
make
make test
```

## Быстрый старт

```bash
./relicc run examples/fib.rl                 # native
./relicc build examples/ffi_puts.rl -o /tmp/ffi --target c
/tmp/ffi
./relicc build examples/modules/main.rl -o /tmp/mod --target c
```

## Примеры

### Базовый
```rl
i32 add(i32 a, i32 b) {
    a + b
}

i32 main() {
    mut i32 x = 40;
    x = add(x, 2);
    x
}
```

### FFI (C backend)
```rl
extern "C" i32 puts(*char s);

i32 main() {
    puts("Hello from Relic FFI");
    0
}
```

### Struct (C backend)
```rl
struct Point {
    i32 x;
    i32 y;
}

i32 sum_point(Point p) {
    p.x + p.y
}

i32 main() {
    mut Point p = Point { x: 20, y: 22 };
    sum_point(p)
}
```

### Modules
`examples/modules/math.rl`
```rl
pub i32 add(i32 a, i32 b) { a + b }
```

`examples/modules/main.rl`
```rl
import math;

i32 main() { add(40, 2) }
```

## Модули / проект (гибридная модель)

- **Name-based import:** `import net.http;` -> `net/http.rl` (относительно файла или `src/`)
- **Path import:** `import "foo.rl";`
- **Без манифеста (простая сборка):** `relicc build src/main.rl -o app`
- **Cargo-like режим (план/совместимый формат):** `relic.toml` + `relicc build/run/test` (минимальный workflow)

## FFI

- `extern "C"` декларации поддерживаются
- Для биндингов есть команда:
  ```bash
  ./relicc bind /usr/include/stdio.h -o build/stdio_bind.rl
  ```
  (best-effort генератор на базе `clang -ast-dump=json`; требует доработки под полный маппинг типов)

## Ограничения текущей версии

- Native x86_64 backend пока полностью покрывает базовое подмножество (арифметика/ветвления/функции/generics)
- Struct/enum/match/pointer-heavy код сейчас наиболее стабильно собирать через `--target c`
- `enum/match` lowering пока частичный (парсинг/AST есть)
- Нет полноценного пакетного менеджера/registry

## Тесты

```bash
make test
bash tests/smoke_full.sh
```
