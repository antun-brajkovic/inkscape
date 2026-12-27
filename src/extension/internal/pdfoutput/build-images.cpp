// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Specific functionality for image handling
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "bad-uri-exception.h"
#include "build-drawing.h"
#include "build-page.h"
#include "colors/document-cms.h"
#include "colors/cms/profile.h"
#include "colors/cms/transform-surface.h"
#include "colors/spaces/cms.h"
#include "display/cairo-utils.h"
#include "display/drawing-item.h"
#include "document.h"
#include "helper/pixbuf-ops.h"
#include "object/sp-image.h"
#include "object/sp-root.h"
#include "object/uri.h"
#include "page-manager.h"
#include "style.h"
#include "svg/svg.h"
#include "util/units.h"
#include "util/uri.h"
#include "xml/href-attribute-helper.h"
#include "xml/repr.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

namespace Inkscape::Extension::Internal::PdfBuilder {

static CapyPDF_Rendering_Intent get_pdf_intent(Colors::RenderingIntent intent)
{
    switch (intent) {
        case Colors::RenderingIntent::RELATIVE_COLORIMETRIC:
        case Colors::RenderingIntent::RELATIVE_COLORIMETRIC_NOBPC:
            return CAPY_RI_RELATIVE_COLORIMETRIC;
        case Colors::RenderingIntent::ABSOLUTE_COLORIMETRIC:
            return CAPY_RI_ABSOLUTE_COLORIMETRIC;
        case Colors::RenderingIntent::SATURATION:
            return CAPY_RI_SATURATION;
        case Colors::RenderingIntent::UNKNOWN:
        case Colors::RenderingIntent::AUTO:
        case Colors::RenderingIntent::PERCEPTUAL:
        default:
            return CAPY_RI_PERCEPTUAL;
    }
}

static CapyPDF_Image_Interpolation get_interpolation(SPImageRendering rendering)
{
    switch (rendering) {
        case SP_CSS_IMAGE_RENDERING_OPTIMIZEQUALITY:
            return CAPY_INTERPOLATION_SMOOTH;
            break;
        case SP_CSS_IMAGE_RENDERING_OPTIMIZESPEED:
        case SP_CSS_IMAGE_RENDERING_PIXELATED:
        case SP_CSS_IMAGE_RENDERING_CRISPEDGES:
            return CAPY_INTERPOLATION_PIXELATED;
            break;
        case SP_CSS_IMAGE_RENDERING_AUTO:
        default:
            break;
    }
    return CAPY_INTERPOLATION_AUTO;
}

/**
 * Draw the raster data stored in URI into the PDF context.
 */
void DrawContext::paint_raster(SPImage const *image)
{
    auto image_box = image->bbox(Geom::identity(), SPItem::GEOMETRIC_BBOX);
    if (!image_box) {
        g_warning("Couldn't get the size of image, ignoring in PDF output.");
        return;
    }

    auto props = capypdf::ImagePdfProperties();
    props.set_interpolate(get_interpolation(image->style->image_rendering.computed));
    if (_doc._output_space) {
        props.set_conversion_intent(get_pdf_intent(_doc._output_space->getIntent()));
    }

    // If pixbuf is requested AFTER getURI it will sometimes return zero. This is a bug.
    auto img_width = image->pixbuf->width();
    auto img_height = image->pixbuf->height();

    auto href = Inkscape::getHrefAttribute(*image->getRepr()).second;
    auto [base64, base64_type] = extract_uri_data(href);
    std::optional<CapyPDF_ImageId> raster_id;
    std::unique_ptr<SPDocument> svg;
    bool preserve_embedded_cmyk = false;
    bool ignore_svg_cmyk_reference = false;
    std::shared_ptr<Colors::CMS::Profile> referenced_cmyk_profile;

    auto add_cmyk_image = [&]() -> std::optional<CapyPDF_ImageId> {
        auto output_profile = _doc._output_space ? _doc._output_space->getProfile() : nullptr;
        if (!output_profile) {
            g_warning("The document CMYK output profile is unavailable for raster conversion.");
            return {};
        }

        // The document owns this pixbuf through a const shared pointer. Convert
        // a copy so the source image's pixel format remains unchanged.
        Inkscape::Pixbuf pixbuf_copy(*image->pixbuf);
        auto pixbuf = pixbuf_copy.getPixbufRaw(true);
        auto const width = gdk_pixbuf_get_width(pixbuf);
        auto const height = gdk_pixbuf_get_height(pixbuf);
        auto const stride = gdk_pixbuf_get_rowstride(pixbuf);
        auto const channels = gdk_pixbuf_get_n_channels(pixbuf);
        auto const has_alpha = gdk_pixbuf_get_has_alpha(pixbuf);
        if (width <= 0 || height <= 0 || channels != (has_alpha ? 4 : 3)) {
            g_warning("Unsupported raster pixel format for CMYK PDF conversion.");
            return {};
        }

        std::shared_ptr<Colors::CMS::Profile> source_profile;
        bool profile_from_svg_reference = false;

        // An SVG color-profile reference takes precedence over metadata in the
        // raster file, as specified by the image element.
        if (image->color_profile && !ignore_svg_cmyk_reference) {
            if (auto space = image->document->getDocumentCMS().getSpaceByName(image->color_profile)) {
                source_profile = space->getProfile();
                profile_from_svg_reference = static_cast<bool>(source_profile);
            }
        }

        // GdkPixbuf exposes embedded ICC data as a base64 option for loaders
        // that support it (for example JPEG). The decoded pixels are RGB, so
        // only an RGB source profile can be applied directly here.
        if (!source_profile) {
            if (auto icc_option = gdk_pixbuf_get_option(pixbuf, "icc-profile")) {
                gsize profile_size = 0;
                auto profile_data = g_base64_decode(icc_option, &profile_size);
                if (profile_data) {
                    source_profile = Colors::CMS::Profile::create_from_data(
                        std::string(reinterpret_cast<char const *>(profile_data), profile_size));
                    g_free(profile_data);
                    preserve_embedded_cmyk = source_profile && source_profile->getColorSpace() == cmsSigCmykData;
                }
            }
        }

        if (source_profile && source_profile->getColorSpace() != cmsSigRgbData) {
            if (source_profile->getColorSpace() == cmsSigCmykData && profile_from_svg_reference) {
                referenced_cmyk_profile = source_profile;
                return {};
            }
            if (preserve_embedded_cmyk) {
                g_message("Preserving the raster image's embedded CMYK profile in PDF output.");
                return {};
            }
            g_warning("The raster image source profile is not RGB; interpreting decoded pixels as sRGB.");
            source_profile.reset();
        }
        if (!source_profile) source_profile = Colors::CMS::Profile::create_srgb();

        auto transform = Colors::CMS::TransformSurface::create<std::uint8_t, std::uint8_t>(
            source_profile, output_profile, _doc._output_space->getIntent(),
            nullptr, Colors::RenderingIntent::AUTO, false, false, has_alpha, has_alpha);
        if (!transform) {
            g_warning("Could not create an ICC transform for a raster image.");
            return {};
        }

        auto const pixel_count = static_cast<std::size_t>(width) * height;
        auto const output_channels = has_alpha ? 5u : 4u;
        std::vector<std::uint8_t> converted(pixel_count * output_channels);
        transform.do_transform(width, height, gdk_pixbuf_get_pixels(pixbuf), converted.data(), stride,
                               static_cast<int>(width * output_channels));

        std::vector<char> cmyk(pixel_count * 4);
        std::vector<char> alpha;
        if (has_alpha) alpha.resize(pixel_count);
        for (std::size_t i = 0; i < pixel_count; ++i) {
            for (std::size_t channel = 0; channel < 4; ++channel) {
                cmyk[i * 4 + channel] = converted[i * output_channels + channel];
            }
            if (has_alpha) alpha[i] = converted[i * output_channels + 4];
        }

        auto builder = capypdf::RasterImageBuilder();
        builder.set_size(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        builder.set_colorspace(CAPY_IMAGE_CS_CMYK);
        builder.set_pixel_depth(8);
        builder.set_pixel_data(cmyk.data(), cmyk.size());
        if (has_alpha) {
            builder.set_alpha_depth(8);
            builder.set_alpha_data(alpha.data(), alpha.size());
        }
        auto raster_image = builder.build();
        return _doc.generator().add_image(raster_image, props);
    };

    gsize decoded_len = 0;
    const char *decoded = nullptr;

    if (base64_type == Base64Data::NONE) {
        // We don't use Inkscape::URI for base64 because if it's memory limits
        try {
            auto uri = image->getURI();
            if (uri.getMimeType() == "image/svg+xml") {
                svg = SPDocument::createNewDoc(uri.toNativeFilename().c_str());
            } else if (_doc._output_space) {
                raster_id = add_cmyk_image();
                if (!raster_id && referenced_cmyk_profile) {
                    auto raster = _doc._gen.load_image(uri.toNativeFilename().c_str());
                    if (raster.get_colorspace() == CAPY_IMAGE_CS_CMYK) {
                        auto profile_data = referenced_cmyk_profile->dumpData();
                        raster.set_icc_profile(reinterpret_cast<char const *>(profile_data.data()), profile_data.size());
                        raster_id = _doc._gen.add_image(raster, props);
                    } else {
                        g_warning("The SVG references a CMYK profile, but its source image is not CMYK; using the decoded RGB image.");
                        ignore_svg_cmyk_reference = true;
                        referenced_cmyk_profile.reset();
                        raster_id = add_cmyk_image();
                    }
                }
                if (!raster_id && preserve_embedded_cmyk) {
                    // CapyPDF's source-image path keeps the JPEG's embedded
                    // CMYK profile and its original sample values.
                    raster_id = _doc.get_image(uri.toNativeFilename(), props);
                }
            } else {
                // This is cached against the doc cache as the same filename might
                // be loaded multiple times in the same document.
                raster_id = _doc.get_image(uri.toNativeFilename(), props);
            }
        } catch (Inkscape::BadURIException const &e) {
            g_warning("Couldn't read image: %s", e.what());
        } catch (std::exception const &e) {
            g_warning("Could not add image file to PDF: %s", e.what());
        }
    } else {
        decoded = (char *)g_base64_decode(base64, &decoded_len);
    }

    if (decoded && base64_type == Base64Data::RASTER) {
        try {
            if (_doc._output_space) {
                raster_id = add_cmyk_image();
                if (!raster_id && referenced_cmyk_profile) {
                    auto raster = _doc._gen.load_image_from_memory(decoded, decoded_len);
                    if (raster.get_colorspace() == CAPY_IMAGE_CS_CMYK) {
                        auto profile_data = referenced_cmyk_profile->dumpData();
                        raster.set_icc_profile(reinterpret_cast<char const *>(profile_data.data()), profile_data.size());
                        raster_id = _doc._gen.add_image(raster, props);
                    } else {
                        g_warning("The SVG references a CMYK profile, but its source image is not CMYK; using the decoded RGB image.");
                        ignore_svg_cmyk_reference = true;
                        referenced_cmyk_profile.reset();
                        raster_id = add_cmyk_image();
                    }
                }
                if (!raster_id && preserve_embedded_cmyk) {
                    auto raster = _doc._gen.load_image_from_memory(decoded, decoded_len);
                    raster_id = _doc._gen.add_image(raster, props);
                }
            } else {
                // Note this memory image is not cached.
                auto raster = _doc._gen.load_image_from_memory(decoded, decoded_len);
                raster_id = _doc._gen.add_image(raster, props);
            }
        } catch (std::exception &e) {
            g_warning("Could not add image file to PDF: %s", e.what());
        }
    }

    if (decoded && base64_type == Base64Data::SVG) {
        // Sizing and painting the loaded document depends on the SVG being
        // up to date and having a viewBox and width/height that makes sense.
        svg = SPDocument::createNewDocFromMem({decoded, decoded_len});
    }

    if (svg) {
        svg->ensureUpToDate();
        auto doc_width = svg->getWidth().value("px");
        auto doc_height = svg->getHeight().value("px");

        // The inside is how the SVG is painted wrt its own viewbox in the svg tag.
        auto inside_box = svg->getRoot()->get_paintbox(doc_width, doc_height, svg->getViewBox());
        auto inside =
            Geom::Affine(inside_box->width(), 0, 0, inside_box->height(), inside_box->left(), inside_box->bottom());

        // The outside is where on the document this svg will be placed.
        auto outside_box = image->get_paintbox(doc_width, doc_height, image_box);
        auto outside =
            Geom::Affine(outside_box->width(), 0, 0, outside_box->height(), outside_box->left(), outside_box->bottom());

        if (auto drawing_id = _doc.item_to_transparency_group(svg->getRoot())) {
            _ctx.cmd_q();
            // Clip to the outside box, because svg's can run over their defined edges.
            set_clip_rectangle(outside_box);

            // The inverse of Inside reduces the svg rendering to a unit square.
            transform(inside.inverse() * outside);

            _ctx.cmd_Do(*drawing_id);
            _ctx.cmd_Q();
        } else {
            g_warning("Unable to paint embedded SVG image into PDF.");
        }
    } else if (raster_id) {
        // Format the width and height into a transformation matrix, the image is a unit square painted
        // from the bottom upwards so must be scaled out and flipped. No cropping is needed.
        auto paint_box = image->get_paintbox(img_width, img_height, image_box);
        auto outside =
            Geom::Affine(paint_box->width(), 0, 0, -paint_box->height(), paint_box->left(), paint_box->bottom());

        _ctx.cmd_q();
        transform(outside);
        _ctx.cmd_Do(*raster_id);
        _ctx.cmd_Q();
    } else {
        g_warning("No image loaded for image tag.");
    }

    g_free(const_cast<char *>(decoded));
}

/**
 * Draw an item as a bitmap and return.
 *
 * @arg item - The SPItem to convert to a bitmap
 * @arg tr - Item transformation to apply
 * @arg resolution - The DPI resolution to use.
 * @arg antialias - Optionally turn off antialiasing.
 */
void DrawContext::paint_item_to_raster(SPItem const *item, Geom::Affine const &tr, double resolution, bool antialias)
{
    auto doc = item->document;

    std::vector<SPItem const *> items = {item};
    auto const bbox = item->visualBounds(item->i2doc_affine(), true, false, true);
    auto const gbox = item->visualBounds(Geom::identity(), true, false, true);
    auto aa = antialias ? Antialiasing::Good : Antialiasing::None;

    auto pb = std::unique_ptr<Pixbuf>{sp_generate_internal_bitmap(doc, *bbox, resolution, items, false, nullptr, 1, aa)};
    if (!pb || pb->height() <= 0) {
        return;
    }

    auto surface = pb->getSurfaceRaw();

    cairo_surface_flush(surface);
    // cairo_surface_write_to_png(surface, "/tmp/out.png");
    auto data = cairo_image_surface_get_data(surface);
    auto width = cairo_image_surface_get_width(surface);
    auto height = cairo_image_surface_get_height(surface);
    auto stride = cairo_image_surface_get_stride(surface);

    auto builder = capypdf::RasterImageBuilder();
    builder.set_size(width, pb->height());
    builder.set_pixel_depth(8);
    builder.set_alpha_depth(8);

    std::vector<std::uint8_t> rgb;
    std::vector<char> pixels;
    std::vector<char> alpha;
    rgb.reserve(width * height * 3);
    alpha.reserve(width * height * 1);

    // Split the color and alpha from each other
    for (int y = 0; y < height; y++) {
        int p = y * stride;
        for (int x = 0; x < width; x++) {
            // Cairo surfaces are alpha pre-multiplied, PDF is not.
            rgb.push_back(unpremul_alpha(data[p + 2], data[p + 3]));
            rgb.push_back(unpremul_alpha(data[p + 1], data[p + 3]));
            rgb.push_back(unpremul_alpha(data[p], data[p + 3]));
            alpha.push_back(data[p + 3]);
            p += 4;
        }
    }

    if (_doc._output_space) {
        auto output_profile = _doc._output_space->getProfile();
        if (output_profile) {
            auto transform = Colors::CMS::TransformSurface::create<std::uint8_t, std::uint8_t>(
                Colors::CMS::Profile::create_srgb(), output_profile, _doc._output_space->getIntent(), nullptr,
                Colors::RenderingIntent::AUTO, false, false, false, false);
            if (transform) {
                std::vector<std::uint8_t> cmyk(static_cast<std::size_t>(width) * height * 4);
                transform.do_transform(width, height, rgb.data(), cmyk.data(), width * 3, width * 4);
                pixels.assign(cmyk.begin(), cmyk.end());
                builder.set_colorspace(CAPY_IMAGE_CS_CMYK);
            } else {
                g_warning("Could not convert a rasterized SVG filter to the document CMYK profile; keeping RGB pixels.");
                pixels.assign(rgb.begin(), rgb.end());
                builder.set_colorspace(CAPY_IMAGE_CS_RGB);
            }
        } else {
            g_warning("Could not convert a rasterized SVG filter to the document CMYK profile; keeping RGB pixels.");
            pixels.assign(rgb.begin(), rgb.end());
            builder.set_colorspace(CAPY_IMAGE_CS_RGB);
        }
    } else {
        pixels.assign(rgb.begin(), rgb.end());
        builder.set_colorspace(CAPY_IMAGE_CS_RGB);
    }

    builder.set_pixel_data(pixels.data(), pixels.size());
    builder.set_alpha_data(alpha.data(), alpha.size());

    auto image = builder.build();

    auto boxtr = Geom::Affine(gbox->width(), 0, 0, -gbox->height(), gbox->left(), gbox->bottom());
    auto props = capypdf::ImagePdfProperties();

    auto image_id = _doc.generator().add_image(image, props);
    _ctx.cmd_q();
    transform(boxtr * tr);
    _ctx.cmd_Do(image_id);
    _ctx.cmd_Q();
}

} // namespace Inkscape::Extension::Internal::PdfBuilder
