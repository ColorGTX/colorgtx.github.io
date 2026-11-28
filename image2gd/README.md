# Image to Objects (Geode, GD 2.2, Android)

## Сборка с телефона (без NDK)
1. Создай аккаунт на github.com, новый репозиторий, загрузи туда ВСЕ файлы этого архива
   (включая папку .github). В mod.json поменяй "yourname" на свой ник.
2. Вкладка Actions -> Build -> Run workflow. Через ~10 минут внизу страницы запуска в Artifacts
   скачай "image2gd" -> внутри файл .geode.
3. Положи .geode в папку  Android/media/com.geode.launcher/game/geode/mods/
   (или открой файл через Geode Launcher).

## Использование
1. Картинку назови input.png (или input.jpg) и положи в
   Android/media/com.geode.launcher/game/geode/config/yourname.image2gd/
2. Открой редактор -> Пауза -> кнопка «Img>Obj» слева внизу.
3. Повторное нажатие во время расчёта останавливает его.
4. Настройки: Geode -> моды -> Image to Objects -> настройки.
5. Свой список ID объектов: файл ids.txt в той же папке (числа через пробел). Если он есть,
   автоподбор декораций отключается.

## Если сборка упала
Скопируй текст ошибки из Actions и пришли в чат — поправлю.
