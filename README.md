# Feeling Stuck — بين بابين (3D)

**ابحث • اكتشف • ابتكر • اخترع**

مقطع عمودي 720×1280، 46 ثانية، يختصر بأسلوبنا الخاص أفكار حلقة
«Feeling Stuck — الشعور بأنك عالق بين خيارين» من بودكاست Zengeen Plus:
طائر صغير مريّش عالق بين باب ذهبي (المستقبل) وباب حجري مغطى ببطاقات
قواعد وسلسلة (رضا الناس)، ثم يختار بصدق ويطير عبر الباب الذهبي.
التعليق الصوتي عراقي من إنتاجنا وتلخيصنا الخاص، وليس صوت مقدم البودكاست.

A 46-second vertical 720×1280 clip summarizing, in our own words and voice,
the Zengeen Plus episode "Feeling Stuck". A small feathered bird stands
between a golden door (the future) and a stone door covered in rule-cards
and a chain (pleasing people), then chooses honestly and flies through.

## لماذا محرك خاص؟ / Why a custom engine?

بحثنا أولاً: الجهاز لا يحتوي Blender ولا Chromium/WebGL ولا مكتبات سياق
GL، لكنه يحتوي gcc. فاخترعنا الأداة الناقصة: محرك رندر 3D حقيقي بلغة C
(`src/renderer3d.c`) — إسقاط منظوري، مثلثات ثلاثية الأبعاد، z-buffer،
استيفاء صحيح منظورياً، وتظليل PBR لكل بكسل. الكاميرا تتحرك وتدور
وتنخفض وتصعد، فالعمق والبارالاكس حقيقيان، وليسا طبقات 2.5D.

We searched first: no Blender, no Chromium/WebGL, no GL context libraries
on this machine, but gcc is present. So we invented the missing tool: a
true software 3D renderer in C with perspective projection, a z-buffer,
perspective-correct interpolation and per-pixel PBR-style shading.

## النقاط الـ12 / The 12 techniques

كل تقنية مطبقة فعلياً في فضاء ثلاثي الأبعاد ومعنونة على الشاشة بترتيبها:

| # | Technique | How it is implemented |
|---|-----------|-----------------------|
| 1 | Instancing | One mini-door mesh instanced ~90× across a 3D field |
| 2 | PBR Materials | GGX specular + Schlick fresnel, roughness/metalness, procedural stone/brushed/tile textures, stone/metal/gloss sample orbs, IBL sky reflection |
| 3 | Ray Tracing | Analytic per-pixel reflection rays on the floor (ray–plane vs both doors, ray–sphere vs the bird) + visible bounce-ray paths |
| 4 | Subdivision Surface | Bird body mesh subdivides 8→28 segments in view; vertex noise relaxes; flat normals blend to smooth |
| 5 | Feather Groom | ~260 instanced feather quads on the body surface, fluttering |
| 6 | Inverse Kinematics | Analytic two-bone IK legs; feet planted and stepping on the floor |
| 7 | Rayleigh Scattering | Sky shader with wavelength⁻⁴ blue and a warm horizon |
| 8 | Emission | Emissive door core + chest core + matching point light and glow |
| 9 | Volumetric Light | Additive light-cone meshes from the golden door + drifting dust |
| 10 | Motion Blur | 4-subframe HDR accumulation during the leap |
| 11 | Quaternion Rotation | Quaternion slerp tumble (0→π→2π) through the doorway |
| 12 | ACES Tone Mapping | ACES fitted filmic curve as the final grade |

## البناء / Build

```sh
gcc -O3 -march=native -o src/renderer3d src/renderer3d.c -lm
python3 src/build.py preview   # preview frames in preview/
python3 src/build.py final     # final/feeling-stuck-3d.mp4 (4 parallel segments)
```

المتطلبات: gcc، python3 مع Pillow، ffmpeg، خط Noto Naskh Arabic.
Requirements: gcc, python3 + Pillow, ffmpeg, Noto Naskh Arabic font.

## الاستضافة / Hosting (GitHub Pages)

`index.html` صفحة ثابتة جاهزة لـ GitHub Pages: تعرض المشروع ومعاينة
3D تفاعلية (Three.js عبر CDN) لمشهد البابين، ويمكن تدوير الكاميرا فيها.
فعّل Pages من إعدادات المستودع (Settings → Pages → Deploy from branch)
بعد دفع هذا المجلد كمستودع.

`index.html` is a GitHub Pages-ready static page presenting the project
with an interactive Three.js preview of the two-doors scene (drag to orbit).
Enable Pages in the repository settings after pushing this folder.

## بنية المشروع / Layout

- `src/renderer3d.c` — محرك الـ3D والمشهد والحركة
- `src/build.py` — العناوين والترجمة العربية وبطاقة النهاية وخلط الصوت
- `audio/` — التعليق العراقي والموسيقى (إنتاجنا)
- `final/feeling-stuck-3d.mp4` — المقطع النهائي
- `preview/` — إطارات معاينة وورقة اتصال
- `index.html` — صفحة العرض والاستضافة
