[Inkscape Developer Documentation](readme.md) /

# SVG color and effect limits in PDF export

This page describes the behavior of Inkscape's internal CapyPDF exporter. It is
about export behavior, not a guarantee that every PDF consumer or print service
will interpret the file identically.

## Color profiles

- The PDF 1.6 CMYK option requires a valid CMYK output profile attached to the
  SVG document. The exporter embeds that profile as the PDF output intent and
  uses it as the device CMYK profile.
- The output profile's SVG `rendering-intent` is used for color and raster
  conversion. `auto` and an unspecified intent use perceptual rendering. PDF
  image conversion properties receive the corresponding PDF rendering intent;
  Inkscape's relative-colorimetric-without-BPC setting maps to PDF relative
  colorimetric because PDF has no separate no-BPC rendering intent.
- Explicit DeviceCMYK colors are written as CMYK values. Other solid colors are
  converted to the document output profile when one is set. Explicitly
  profiled solid colors retain their own ICC profile in the PDF.
- When a document CMYK output profile is set, raster images are decoded to RGB
  and converted with the output profile before being written as CMYK image
  data. Their alpha is kept separately. The source is chosen in this order:
  the image element's SVG `color-profile` reference, an embedded RGB ICC profile
  exposed by GdkPixbuf, then sRGB. An embedded CMYK profile is preserved with
  the original CMYK image samples through CapyPDF's source-image path. A CMYK
  SVG `color-profile` reference is attached to the raw source image when its
  samples are CMYK. If the source image is RGB, the CMYK reference cannot be
  applied to GdkPixbuf's decoded RGB pixels; the exporter warns and uses the
  decoded image instead. A CMYK output profile does not force ICCBased source
  images into the document output profile; their source profile and samples are
  retained for the PDF consumer to interpret.
  Without a document CMYK output profile, raster images follow the existing PDF
  image path.
- Linear, radial, and mesh gradients and vector tiling patterns are emitted as
  PDF shading or pattern content. Gradient colors are converted for the output
  profile where supported; gradient transparency is represented with PDF soft
  masks and transparency groups.

## Filters and rasterization

SVG filter effects do not have a direct equivalent in the PDF drawing model
used by this exporter. With **Rasterize filter effects** enabled (the default),
each filtered item is rendered to an RGB image with a separate alpha channel at
the selected DPI, then its color pixels are converted to the document CMYK
profile when one is set. Its filter appearance is retained, but the result is
no longer vector. If the ICC conversion fails, the exporter warns and keeps the
RGB pixels. Higher DPI increases detail and file size.

With **Rasterize filter effects** disabled, filtered items are drawn through
the ordinary PDF path and their SVG filter effects are omitted. Masks that
contain filtered items cause the affected masked item to be rasterized when the
option is enabled. Clip paths remain vector clips.

## Transparency and other effects

Object opacity, fill and stroke opacity, supported blend modes, and gradient
transparency are represented with PDF graphics states, transparency groups,
and soft masks. These remain PDF transparency constructs rather than being
flattened into one page bitmap. RGB image regions can remain if an ICC
conversion fails and the exporter reports a warning.

Unsupported paint or color conversions can produce exporter warnings and may
fall back to black. Check the export log when an object does not appear as
expected. This exporter does not promise that arbitrary SVG extensions or
external resources are converted to the document CMYK profile.
