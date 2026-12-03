# Terrain v1 (Windows Development Build)

Create **Object → Shapes → Terrain**. The terrain is a static heightfield mesh
with a matching triangle collider. Its dimensions are square and resolution is
bounded to 2–128 cells per side. Scale/rotation use the normal object Transform.

In Inspector → Terrain, set size, resolution and flat/smooth normals. Enable
**Edit terrain brush**, select Raise, Lower, Smooth, Flatten or Paint surface,
then drag the left mouse button on the terrain. Radius is in local terrain
units; strength controls the sculpting rate. Flatten has an explicit target
height. Disable brush editing to restore ordinary selection and transform tools.
A stroke is one undo snapshot. Resolution changes resample existing heights.

Surface painting assigns squares or individual triangles to one of four palette
entries (0–3). This v1 uses solid colors and hard face boundaries; it does not blend textures.
Palette colors are under the collapsed **Terrain surfaces** group. The renderer
uses normal submeshes/materials for these entries, including shadows and the
existing GPU-instancing setting. Empty palette ranges do not shift colors.

Terrain data, palette, normal mode and settings live in the scene mesh reference.
Saving/loading, duplicating and Play snapshots preserve that data. Generated GPU
meshes and palette material pointers are derived, not separate project assets.
The Terrain enabled and Terrain collision switches are stored with the terrain.
The collider uses the same saved heightfield in Play and exported Windows games.

No vegetation, streaming, holes, texture layers or overhangs are included.
Manual checks after automated verification: brush feel and edge strokes, one-step
undo/redo, low-poly versus smooth appearance, Play/Stop and walking over slopes.

## Режимы кисти во вьюпорте

В Edit выберите включённый Terrain: над видом доступны «Гизмо / Ландшафт».
«Ландшафт» заменяет инструменты трансформации полями кисти из Inspector:
поднять, опустить, сгладить, выровнять, покрасить, радиус и сила. Для выравнивания
доступна высота, для покраски — слот, цвет и «Квадраты / Треугольники».
Кисть показывает контур на поверхности; радиус задан в локальных единицах Terrain.
Возврат к гизмо сохраняет инструмент трансформации, Local/World, snap и кисть.
В Play и без выбранного включённого Terrain кисть не действует.
Нажатие должно начаться на поверхности: перенос зажатой ЛКМ с тулбара или после
навигации не начинает мазок. Один мазок — один undo, redo восстанавливает его.

Квадратный режим красит обе грани клетки, треугольный — каждую отдельно по
попаданию центра грани в радиус. Переключение режима не меняет уже нанесённый
цвет. Режим и оба цвета сохраняются в сцене; старые сцены наследуют цвет клетки
для обеих граней. Диагональ, геометрия, нормали и коллизия остаются общими.
