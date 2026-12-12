# Relic

**Relic** — маленький системный язык в стиле “C with templates” с современным touch (tail-expression) и нативным компилятором.

Это prod-ready skeleton: полный пайплайн `source -> lexer -> parser -> AST -> sema -> IR -> x86_64 asm -> native binary`.

## Особенности (MVP)

- Компилятор `relicc` написан на C
- Цель: Linux x86_64 (System V ABI)
- Собственный codegen в AT&T asm (`.s`) + линковка через `cc`
- C-like синтаксис
- Const по умолчанию, мутабельность через `mut`
- Generic-функции (monomorphization, zero-cost на уровне рантайма)
- Tail-expression (последнее выражение в блоке без `;` возвращает значение)
- Понятные диагностики `file:line:col: error: ...`

## Требования

- Linux x86_64
- `cc` (gcc/clang)
- `make`

## Сборка

```bash
make
```

## CLI

```bash
./relicc help
./relicc check examples/hello.rl
./relicc emit-ir examples/generic_id.rl
./relicc emit-asm examples/fib.rl -o build/fib.s
./relicc build examples/fib.rl -o build/fib
./relicc run examples/fib.rl
```

## Пример синтаксиса

```rl
i32 add(i32 a, i32 b) {
    a + b
}

T id<T>(T x) {
    x
}

i32 main() {
    mut i32 x = id<i32>(41);
    i32 y = 1;      // const по умолчанию

    if (x > 0) {
        x = add(x, y);
    } else {
        x = 0;
    }

    while (x < 43) {
        x = x + 1;
    }

    x               // tail-expression
}
```

## Правила языка (MVP)

- Функции: `RetType name(Type a, Type b) { ... }`
- Generic-функции: `RetType name<T>(T x) { ... }`
- Вызов generic: `name<i32>(x)` (явные type args)
- Переменные: `i32 x = 1;` (const), `mut i32 x = 1;` (mutable)
- Присваивание разрешено только для `mut`
- Управление потоком: `if (cond) { ... } else { ... }`, `while (cond) { ... }`
- `return expr;` поддерживается; также работает tail-expression
- Типы: `i32`, `i64`, `bool`, `void`

## Архитектура

- `src/lexer.*` — токенизация
- `src/parser.*` / `src/ast.*` — парсинг и AST
- `src/sema.*` / `src/types.*` — проверка типов, mutability, мономорфизация generic-функций
- `src/ir.*` — низкоуровневый IR
- `src/codegen_x64.*` — генерация x86_64 AT&T asm
- `src/main.c` — CLI/driver

## Ограничения MVP

- Только Linux x86_64
- Только целочисленные типы + `bool` + `void`
- Generic только для функций, только явные type args
- До 6 аргументов функции (регистры SysV)
- Нет строк, struct, массивов, модулей, float
- Минимальные оптимизации (peephole/простая генерация)

## Тесты

```bash
make test
```

или

```bash
bash tests/smoke.sh
```
