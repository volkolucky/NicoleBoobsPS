# nicoleboobsPS

Локальный сервер ZZZ CBT1 0.1.0 OS на C++20. SDK и игровой сервер работают на 127.0.0.1. Поддерживаются консольные команды боя, выбора аватара и отряда, расширенный инвентарь и настройка UID и ника в world.json.

## Сборка

В Windows нужны Git, CMake и Visual Studio 2022 с компонентом «Разработка классических приложений на C++». Запустите build-windows.bat. В Linux запустите ./build-linux.sh, имея CMake и компилятор C++20. При первой сборке CMake скачает фиксированные версии libevent и JsonCpp.

## Запуск

Серверу необходим versions.bundle из клиента ZZZ CBT1 0.1.0 OS. В Windows запустите start-server.bat и укажите путь к этому файлу. В Linux выполните ./start-server.sh /path/to/versions.bundle. Клиент запускается отдельно и должен быть настроен на локальный сервер.

В консоли сервера доступны help, agents, status, squad, fight, avatar и quit. Например: squad nicole caesar lucia, затем fight start. UID и ник задаются в world.json; после изменения нужен перезапуск.

Игровой клиент и versions.bundle в репозиторий не включены. В исходниках содержатся встроенные данные профиля и сцен, необходимые серверу.

Протокол основан на HollowPS (https://git.xeondev.com/reversedrooms/HollowPS), версия 1609636. 
