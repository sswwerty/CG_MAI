# Материалы

PNG-файлы созданы скриптом `tools/make_textures.py`. Программа C++ читает и
декодирует готовые файлы через LodePNG; при запуске изображения не генерируются.
Исходные узоры сделаны для этой работы, сторонние изображения не используются.

| Материал | Albedo | Specular | Emissive |
| --- | --- | --- | --- |
| Circuit | circuit_albedo.png | circuit_specular.png | circuit_emissive.png |
| Ceramic | ceramic_albedo.png | ceramic_specular.png | black.png |
| Fabric | fabric_albedo.png | black.png | black.png |
| Lava | lava_albedo.png | black.png | lava_emissive.png |

`black.png` — служебная текстура 1×1. Чёрный specular умножает зеркальный
компонент на ноль; чёрный emissive добавляет ноль к освещённому цвету.
Albedo и emissive загружаются как sRGB, specular — как линейные данные UNORM.
Свечение Lava получено из периодического многооктавного шума Перлина.
