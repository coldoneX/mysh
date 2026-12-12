# mysh — командный интерпретатор

Учебный командный интерпретатор для UNIX/Linux на C23. Эталон поведения — bash.
Подробное описание возможностей, архитектуры и модели исполнения — в [report.md](report.md).

## Сборка

Нужны `make` и `gcc` или `clang`.

```sh
make              # обычная сборка: ./mysh
make debug        # отладочная: -g -fsanitize=address,undefined
make clean        # удалить результаты сборки
make CC=clang     # сборка другим компилятором
```

## Запуск

```sh
./mysh                    # интерактивный режим (stdin — терминал)
./mysh -c 'echo hi | cat' # выполнить одну строку
./mysh < script.sh        # читать команды из стандартного ввода
./mysh --dump-tokens -c 'echo "a b" | cat'   # поток лексем
./mysh --dump-ast -c 'a && b | c &'          # дерево команд
```

## Проверки

```sh
make test       # автотесты из tests/test.c
make valgrind   # те же тесты под valgrind
make debug      # сборка с ASan и UBSan
make format     # clang-format --dry-run --Werror
make tidy       # clang-tidy
```