[English](README.md) | **العربية** | [中文](README.zh_CN.md) | [Español](README.es.md) | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#البناء)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#البناء)

Archimedes أداة أرشفة من حزمة برامج **GNOME-PLUS**، مكتوبة بلغة C مع
واجهة **GTK 4** / **libadwaita** ومحرك **libarchive**.
معرّف التطبيق: `org.gnome.Archimedes`.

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
- **التشفير**: ZIP و7z بخوارزمية AES-256؛ ويُطلب كلمة المرور عند
  استخراج أرشيف مشفّر واختباره.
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
بالإضافة إلى Meson وNinja وgettext.

**Debian / Ubuntu**

```sh
sudo apt install meson ninja-build gettext \
    libgtk-4-dev libadwaita-1-dev libarchive-dev libglib2.0-dev
```

**Fedora**

```sh
sudo dnf install meson ninja-build gettext \
    gtk4-devel libadwaita-devel libarchive-devel glib2-devel
```

**Arch Linux**

```sh
sudo pacman -S meson ninja gettext gtk4 libadwaita libarchive glib2
```

### أوامر البناء

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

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
```

## الترخيص

GPL-2.0-or-later. النصوص الكاملة في ملفي [COPYING](COPYING) و[LICENSE](LICENSE).
