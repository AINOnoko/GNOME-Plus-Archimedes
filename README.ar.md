[English](README.md) | **العربية** | [中文](README.zh_CN.md) | [Español](README.es.md) | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#البناء)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#البناء)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Archimedes أداة أرشفة من حزمة برامج **GNOME-PLUS**، مكتوبة بلغة C مع
واجهة **GTK 4** / **libadwaita** ومحرك **libarchive**.
معرّف التطبيق: `org.gnome.Archimedes`.

Archimedes تفريعة — عمل مشتق — من [**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller) لباولو
باكيليغا (Paolo Bacchilega) ومساهمي GNOME، أُعيد صياغتها لحزمة GTK 4 /
libadwaita الحديثة مع محرك `libarchive` مباشر وتحسينات متعددة الخيوط
(انظر [الأصل والشكر](#الأصل-والشكر)).

![النافذة الرئيسية لـ Archimedes — السمات الفاتحة والداكنة](docs/screenshot.png)

## الواجهة

- **شريط العنوان**: أزرار التنقل للخلف/للأمام، و**فتح**، والبحث،
  وحقل المسار (`Ctrl+L`) مع زر قائمة المجلد، و**إضافة ملفات**،
  والقائمة الرئيسية (همبرغر). تحتوي القائمة الرئيسية على:
  جديد / فتح / حفظ باسم / إضافة ملفات؛ واستخراج / حذف / اختبار /
  خصائص؛ وفرز حسب ▸؛ وتفضيلات / اختصارات لوحة المفاتيح / تعليمات /
  حول / خروج.
- **جدول الملفات**: أعمدة الاسم / الحجم / النوع / التعديل مع أيقونات
  وأوصاف للأنواع؛ والفرز بالنقر على رأس عمود (أو من القائمة)، ويمكن
  إعادة ترتيب الأعمدة وتغيير عرضها بالفأرة.
- **إدخال «..»** كأول صف في المجلدات الفرعية — للصعود مستوى واحد،
  كما في WinRAR (لا يوجد في جذر الأرشيف: لا يوجد مكان للصعود إليه).
- **تعليق الأرشيف** كقسم فوق قائمة الملفات، عندما يكون للأرشيف تعليق.
- **قائمة سياقية** بالنقر بزر الفأرة الأيمن: فتح، استخراج…، نسخ، قص،
  إعادة تسمية…، حذف.
- **شاشة البدء** دون أرشيف مفتوح: قائمة بالأرشيفات الحديثة.

## الميزات

- **تصفح الأرشيفات**: التنقل بين المجلدات، وحقل المسار، والبحث،
  والفرز حسب الاسم/الحجم/النوع/التاريخ، وقائمة الأرشيفات الحديثة.
  في المجلدات الفرعية يكون أول صف دائمًا هو إدخال «..» للصعود مستوى واحد.
- **الإنشاء والكتابة**: ZIP و7z وTAR وTAR.GZ وTAR.XZ وTAR.BZ2
  وTAR.ZST وTAR.LZ4.
- **القراءة**: RAR وISO وCAB وDEB وغيرها من التنسيقات التي يدعمها libarchive.
- **الاستخراج**: كل الملفات أو المحددة فقط، مع الحفاظ على بنية
  المجلدات واختيار سياسة الاستبدال.
- **تحرير الأرشيفات**: إضافة الإدخالات وحذفها وإعادة تسميتها، مع
  التراجع عن آخر حذف.
- **تعليق الأرشيف**: قراءة تعليق أرشيف ZIP (سجل EOCD)؛ ويُعرض فوق
  قائمة الملفات فقط إذا لم يكن فارغًا.
- **التشفير**: ZIP بخوارزمية AES-256؛ ويُطلب كلمة المرور عند
  استخراج أرشيف مشفّر واختباره. تُنشأ أرشيفات 7z وtar بدون تشفير (كاتب 7z
  في libarchive لا يدعم التشفير)، لذا لا تُعرض كلمة مرور لها ويرفضها
  الخادم الخلفي.
- **التحقق من السلامة** (`اختبار`) وحوار **خصائص** الأرشيف.
- **السحب والإفلات في الاتجاهين**: يمكن إفلات الملفات في نافذة
  التطبيق، وسحبها من أرشيف إلى مدير الملفات (Nautilus وغيره) — حيث
  تُستخرج الملفات في مجلد مؤقت وتُمرَّر كقائمة URI قياسية.
- **التعريب**: الإنجليزية افتراضيًا (النصوص المصدرية)؛ وترجمات لجميع
  لغات الأمم المتحدة الرسمية — العربية والصينية المبسطة والإسبانية
  والروسية والفرنسية (`po/*.po`)، مع صيغ الجمع وفق قواعد كل لغة.
  تتبع اللغة إعدادات النظام المحلية.

## البناء

تم التحقق على Debian 13 (trixie: GTK 4.18، libadwaita 1.7) وعلى
Debian sid (GTK 4.24، libadwaita 1.10).

### المتطلبات

يلزم: GTK ≥ 4.12 وlibadwaita ≥ 1.5 وGLib ≥ 2.76 وlibarchive ≥ 3.6،
بالإضافة إلى Ninja وgettext وإما Meson أو CMake ≥ 3.21 (كلا نظامي البناء
مدعومان ويعطيان النتيجة نفسها).

**Debian / Ubuntu**

```sh
sudo apt install meson cmake ninja-build gettext \
    libgtk-4-dev libadwaita-1-dev libarchive-dev libglib2.0-dev
```

**Fedora**

```sh
sudo dnf install meson cmake ninja-build gettext \
    gtk4-devel libadwaita-devel libarchive-devel glib2-devel
```

**Arch Linux**

```sh
sudo pacman -S meson cmake ninja gettext gtk4 libadwaita libarchive glib2
```

### بناء سريع باستخدام CMake (موصى به)

يختار بناء CMake الإعداد المسبق المناسب لجهازك تلقائيًا (على x86-64 يُكتشف
مستوى التعليمات `x86-64-v3`/`x86-64-v4` من المعالج)، ويبني بوضع release مع
LTO، ويعرض ملخصًا للإعدادات:

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # التثبيت في ~/.local (بدون sudo)
sudo scripts/install.sh --system     # … أو في /usr/local
```

خيارات مفيدة: `scripts/build.sh --profile debug --sanitizers --test`،
`scripts/build.sh --arch x86-64` (ملف تنفيذي محمول)، `scripts/build.sh --native`،
`scripts/install.sh --uninstall`. تعمل إعدادات CMake المسبقة مباشرة أيضًا:

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

تتوفر إعدادات مسبقة لـ x86 (32 بت) وx86-64 وx86-64-v3 وx86-64-v4 وARMv7
وAArch64 وRISC-V 64 وElbrus (e2k، lcc/GNU)، مع ملفات toolchain للبناء
المتقاطع. جميع الخيارات والملفات التعريفية والأمثلة في
[README_BUILD.md](README_BUILD.md).

### البناء باستخدام Meson

```sh
meson setup build
meson compile -C build
meson test -C build        # اختبار محرك libarchive دون واجهة
sudo meson install -C build
```

التثبيت في المجلد الرئيسي دون `sudo`:

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### التشغيل

```sh
archimedes                 # شاشة البدء مع الأرشيفات الحديثة
archimedes archive.zip     # فتح أرشيف محدد
```

يظهر التطبيق أيضًا في قائمة التطبيقات (الملف
`org.gnome.Archimedes.desktop`) ويدعم إجراء «New Archive».

## بنية المشروع

```
src/        الشيفرة المصدرية C (النافذة والعمليات والحوارات ومحرك libarchive)
data/       مخطط GSettings و.desktop والبيانات الوصفية والأيقونات
po/         ترجمات gettext: ar وes وfr وru وzh_CN
tests/      اختبار محرك libarchive دون واجهة
docs/       لقطات شاشة لـ README
cmake/      وحدات CMake (رايات المعماريات، ملفات تعريف التحسين، مساعدات GNOME، ملفات toolchain)
scripts/    build.sh / install.sh — البناء والتثبيت عبر CMake بأمر واحد
```

نقاط دخول البناء: `meson.build` (Meson) و`CMakeLists.txt` +
`CMakePresets.json` (CMake، انظر [README_BUILD.md](README_BUILD.md)).

## الأصل والشكر

يستند Archimedes إلى [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller)، مدير الأرشيفات في سطح مكتب
GNOME، الذي كتبه أصلًا **باولو باكيليغا (Paolo Bacchilega)** ويصونه مساهمو
GNOME. تحتفظ وحدات النافذة والأرشيف والحوارات ببنية File Roller وأسمائه
(`fr-window` و`fr-archive` و`fr-application` و`FileData` ← `FrArchiveFile`
و`dlg-*` ← `fr-dialogs`) وأُعيد تنفيذها لـ GTK 4 / libadwaita؛ واستُبدلت
العمليات المساعدة في File Roller بمحرك `libarchive` مباشر مع استخراج متوازٍ
وفاكّ ترميز `.xz` متعدد الخيوط وتحرير ZIP في المكان. يحمل كل ملف في `src/`
معرّف SPDX وإشعار حقوق النشر الأصلي حيثما وُجد نظير في File Roller وإشعار
تعديل وفق GPL-2.0 §2(a). انظر [AUTHORS](AUTHORS).

## الترخيص

GPL-2.0-or-later (رخصة GNU العمومية الإصدار 2 أو، حسب اختيارك، أي إصدار
لاحق). النصوص الكاملة في ملفي [COPYING](COPYING) و[LICENSE](LICENSE).

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller،
  Paolo Bacchilega ومساهمو GNOME
* Copyright © 2025–2026 The GNOME-PLUS Project — مساهمو Archimedes
