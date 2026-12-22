# Лабораторная работа № 4 на Tang Nano 20K

Проект пока проверяет две вещи. Для платы собирается прошивка, которая мигает
светодиодом LED0. В симуляторе отдельный модуль Verilog проходит уровень 0
исходного [стенда](../harness.py). Для сборки и тестов плата не нужна.

## Быстрый старт

Нужны GNU Make, [uv](https://docs.astral.sh/uv/), Python 3.11+ и Icarus Verilog
с командами `iverilog` и `vvp`. Проверено с Icarus 13.0. Из корня репозитория
выполните следующие команды.

```sh
cd lab4/student-verilog
make setup
make check
make integration
```

`make setup` устанавливает в `.venv` версии из [uv.lock](uv.lock), включая
[YoWASP](https://yowasp.org/) для Yosys и nextpnr, Apicula для упаковки прошивки,
cocotb для симуляции и ty для проверки типов. Первый запуск компилирует
WebAssembly и сохраняет кеш в `.venv/wasm`.

| Команда | Что проверяет или создаёт |
|---|---|
| `make check` | Линт, автономные тесты и полная сборка без обращения к плате |
| `make lint` | Icarus, проверка всех модулей в Yosys и `ty check sim` |
| `make sim` | Период LED0, задержки передачи, правильный и ошибочный ответ брокера |
| `make sim WAVES=1` | Дополнительно пишет `build/top/top.fst` и `build/broker_ping/broker_ping.fst` для GTKWave |
| `make integration` | Запускает локальный брокер и симулятор для уровня 0 |
| `make synth` | Синтезирует [top.v](rtl/top.v) в `build/top.json` |
| `make pnr` | Размещает и трассирует схему, пишет `build/pnr.log` и `build/timing.json` |
| `make bitstream` | Собирает `build/top.fs` для Tang Nano 20K |
| `make clean` | Удаляет каталог `build/` |

## Оборудование

Для проверки LED0 достаточно платы и USB-кабеля. На фотографиях ниже также
показаны модули для следующих этапов. Нажмите на фото, чтобы открыть оригинал.

| Фото | Компонент | Дополнительные снимки |
|---|---|---|
| [<img src="hardware/IMG_20261221_175200.jpg" width="160" alt="Лицевая сторона Tang Nano 20K">](hardware/IMG_20261221_175200.jpg) | **Sipeed Tang Nano 20K** с ПЛИС Gowin GW2AR | [Обратная сторона](hardware/IMG_20261221_175208.jpg) · [Штыревые разъёмы](hardware/IMG_20261221_175215.jpg) · [Упаковка](hardware/IMG_20261221_175139.jpg) |
| [<img src="hardware/IMG_20261221_175222.jpg" width="160" alt="Символьный ЖК-дисплей МЭЛТ">](hardware/IMG_20261221_175222.jpg) | **МЭЛТ MT-16S2H-2YLG** на две строки по 16 символов | [Маркировка на обороте](hardware/IMG_20261221_175234.jpg) |
| [<img src="hardware/IMG_20261221_175245.jpg" width="160" alt="Ethernet-модуль с разъёмом RJ45">](hardware/IMG_20261221_175245.jpg) | **Ethernet-модуль** с разъёмом HanRun HR961160C. Модель контроллера пока не подтверждена. | [Макетная плата, провода и USB-кабель](hardware/IMG_20261221_175238.jpg) |

## Проверка на плате

Целевая микросхема — GW2AR-LV18QN88C8/I7. Для nextpnr и Apicula используем
семейство `GW2A-18C`. В [ограничениях](constraints/tangnano20k.cst) заданы только
вход тактового сигнала 27 МГц на выводе 4 и LED0 с активным низким уровнем
на выводе 15. См. [пример Sipeed](https://wiki.sipeed.com/hardware/en/tang/tang-nano-20k/example/led.html)
и [назначение выводов в Apicula](https://github.com/YosysHQ/apicula/blob/master/examples/tangnano20k.cst).

Для загрузки нужен [openFPGALoader](https://trabucayre.github.io/openFPGALoader/guide/first-steps.html).
В Manjaro и Arch пакет называется `openfpgaloader`. Makefile ищет программу
в `.tools/usr/bin` и в системном PATH. Команда `make loader-check` проверяет
наличие платы в списке поддерживаемых моделей без доступа к USB.

Подключите Tang Nano 20K по USB и выполните `make load`, чтобы временно загрузить
прошивку в SRAM. LED0 должен менять состояние каждые полсекунды. После отключения
питания содержимое SRAM теряется. Команда оставляет флеш-память без изменений.

## Где подключить Ethernet

[broker_ping.v](rtl/broker_ping.v) после синхронного сброса передаёт `PING\n`
и ожидает `PONG\n`. В каждом направлении байт передаётся по положительному фронту
`clk`, когда одновременно выставлены `valid` и `ready`. До приёма байта
отправитель удерживает его на шине. После ответа `done` и признак ошибки
`error` сохраняются до следующего сброса.

В [тесте](sim/test_broker_ping.py) cocotb передаёт байты из RTL в сокет Python
и возвращает ответ по одному байту. Сам стенд слушает `127.0.0.1` на динамическом
порту. Для физической платы понадобится доступный ей адрес и порт брокера.

Модуль обмена пока работает отдельно от `top`. Следующий шаг — подтвердить модель
Ethernet-контроллера и распиновку модуля, затем подключить к этим двум потокам
драйвер сокета через SPI. Назначения выводов для Ethernet и LCD пока открыты.
Обработка заказов уровней 1–4 остаётся в [реализации на Python](../student-python/).
