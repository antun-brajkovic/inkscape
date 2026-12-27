// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Provide a capypdf exporter for Inkscape
 *
 * Authors:
 *   Martin Owens <doctormo@geek-2.com>
 *
 * Copyright (C) 2024 Authors
 *
 * Released under GNU GPL v2+, read the file 'COPYING' for more information.
 */

#include "pdf-output.h"

#include <glib/gstdio.h>

#include <vector>

#include "build-document.h"
#include "build-page.h"
#include "colors/cms/profile.h"
#include "colors/document-cms.h"
#include "colors/spaces/cms.h"
#include "document.h"
#include "extension/db.h"
#include "extension/internal/latex-text-renderer.h"
#include "extension/output.h"
#include "extension/system.h"
#include "inkscape-version.h"
#include "object/color-profile.h"
#include "object/sp-page.h"
#include "object/sp-root.h"
#include "page-manager.h"
#include "path-chemistry.h"
#include "rdf.h"

namespace Inkscape::Extension::Internal {

namespace {

class TemporaryProfileFile
{
public:
    ~TemporaryProfileFile()
    {
        if (!_path.empty()) {
            g_unlink(_path.c_str());
        }
    }

    std::optional<std::string> write(std::vector<unsigned char> const &data)
    {
        gchar *filename = nullptr;
        GError *error = nullptr;
        auto fd = g_file_open_tmp("inkscape-cmyk-profile-XXXXXX", &filename, &error);
        if (fd < 0) {
            g_warning("Couldn't create temporary CMYK profile file: %s", error->message);
            g_clear_error(&error);
            return {};
        }
        g_close(fd, nullptr);

        if (!g_file_set_contents(filename, reinterpret_cast<char const *>(data.data()),
                                 static_cast<gssize>(data.size()), &error)) {
            g_warning("Couldn't write temporary CMYK profile file: %s", error->message);
            g_unlink(filename);
            g_clear_error(&error);
            g_free(filename);
            return {};
        }

        _path = filename;
        g_free(filename);
        return _path;
    }

private:
    std::string _path;
};

} // namespace

bool PdfOutput::check(Inkscape::Extension::Extension *)
{
    return Inkscape::Extension::db.get("org.inkscape.output.pdf.capypdf");
}

/**
 * Save the PDF file
 */
void PdfOutput::save(Inkscape::Extension::Output *mod, SPDocument *doc, char const *filename)
{
    capypdf::DocumentProperties opt;

    auto root = doc->getRoot();
    if (!root) {
        g_error("Couldn't save PDF, no document root");
        return;
    }

    if (char const *title = rdf_get_work_entity(doc, rdf_find_entity("title"))) {
        opt.set_title(title);
    }
    if (char const *author = rdf_get_work_entity(doc, rdf_find_entity("creator"))) {
        opt.set_author(author);
    }
    // Nothing to set yet.
    // if (char const *subject = rdf_get_work_entity(doc, rdf_find_entity("description"))) {}
    // Nothing to set yet.
    // if (char const *keywords = rdf_get_work_entity(doc, rdf_find_entity("subject"))) {}
    // Nothing to set yet.
    // if (char const *copyright = rdf_get_work_entity(doc, rdf_find_entity("rights"))) {}

    auto creator =
        Glib::ustring::compose("Inkscape %1 (https://inkscape.org)", Inkscape::version_string_without_revision);
    opt.set_creator(creator.c_str());

    TemporaryProfileFile temporary_profile;
    auto &document_cms = doc->getDocumentCMS();
    std::shared_ptr<Colors::Space::CMS> output_space;
    std::shared_ptr<Colors::CMS::Profile> output_profile_data;
    auto output_profile_id = root->getRepr()->attribute("inkscape:output-profile");
    auto output_profile = document_cms.getOutputProfile();
    if (output_profile_id && !output_profile) {
        g_warning("The document's CMYK output profile is missing or invalid.");
        throw Inkscape::Extension::Output::save_failed();
    }
    if (output_profile) {
        auto space = document_cms.getSpaceByName(output_profile->getName());
        auto profile = space ? space->getProfile() : nullptr;
        if (!space || space->getComponentType() != Colors::Space::Type::CMYK || !profile) {
            g_warning("The document's CMYK output profile is invalid.");
            throw Inkscape::Extension::Output::save_failed();
        }

        auto profile_path = temporary_profile.write(profile->dumpData());
        if (!profile_path) {
            throw Inkscape::Extension::Output::save_failed();
        }
        output_space = space;
        output_profile_data = profile;
        opt.set_colorspace(CAPY_DEVICE_CS_CMYK);
        opt.set_device_profile(CAPY_DEVICE_CS_CMYK, profile_path->c_str());
    }

    if (mod->get_param_optiongroup_is("PDFversion", "PDF-1.6-CMYK")) {
        if (!output_space || !output_profile_data) {
            g_warning("CMYK output intent export requires a valid CMYK output profile in the document.");
            throw Inkscape::Extension::Output::save_failed();
        }
        opt.set_pdfx(CAPY_PDFX_4);
        opt.set_output_intent(output_profile_data->getName().c_str());
    }

    auto pdf = PdfBuilder::Document(filename, opt, output_space);
    if (mod->get_param_bool("blurToBitmap")) {
        pdf.set_filter_resolution(mod->get_param_int("resolution"));
    }
    if (mod->get_param_optiongroup_is("textToPath", "paths")) {
        Inkscape::convert_text_to_curves(doc);
    } else if (mod->get_param_optiongroup_is("textToPath", "LaTeX")) {
        pdf.set_text_enabled(false);
        if (!latex_render_document_text_to_file(doc, filename, true)) {
            throw Inkscape::Extension::Output::save_failed();
        }
    }

    // Step 1. Render EVERYTHING in the document out to a single PDF TransparencyGroup
    // This allows the page "positions" to be stored by the offset of the group.
    auto group_ctx = PdfBuilder::ItemContext(pdf, root);
    auto drawing_id = pdf.add_group(group_ctx);

    // FUTURE: If in the future we want PDF files where the items on a page are rendered only
    // in the group for that page, then we have two mechanisms for page separation.
    //   a. Find out if two pages share the same objects, and if they do, use the same root-group
    //   b. Find out if an object is shared by two pages and force it to use a transparency group
    //      at the most useful level. i.e. all children are shared thus share the parent group.

    // Step 2. Enable pages for this document. It SHOULD be a copy by this stage
    auto &pm = doc->getPageManager();
    pm.enablePages();

    uint32_t page = 0;
    // Step 3. Tell the PDF where to draw that whole plate on the PDF pages
    for (auto const &svg_page : pm.getPages()) {
        auto pdf_page = PdfBuilder::PageContext(pdf, svg_page);

        if (!svg_page->isBarePage()) {
            pdf_page.set_pagebox(CAPY_BOX_BLEED, svg_page->getDocumentRect());
            pdf_page.set_pagebox(CAPY_BOX_TRIM, svg_page->getDocumentRect());
            pdf_page.set_pagebox(CAPY_BOX_ART, svg_page->getDocumentMargin());
        }

        if (auto label = svg_page->label()) {
            pdf.set_label(page, label);
        }

        if (drawing_id) {
            pdf_page.paint_drawing(*drawing_id, doc->getRoot()->c2p);
        }
        // Page links / anchors / annotations are added in post processing.
        pdf_page.add_anchors_for_page(svg_page);
        pdf.add_page(pdf_page);
        page++;
    }
    try {
        pdf.write();
    } catch (std::exception &ex) {
        g_warning("Couldn't save pdf file: %s", ex.what());
        throw Inkscape::Extension::Output::save_failed();
    }
}

#include "../clear-n_.h"

void PdfOutput::init()
{
    // clang-format off
    Inkscape::Extension::build_from_mem(
        "<inkscape-extension xmlns=\"" INKSCAPE_EXTENSION_URI "\">\n"
            "<name>Portable Document Format</name>\n"
            "<id>org.inkscape.output.pdf.capypdf</id>\n"
            "<param name=\"PDFversion\" gui-text=\"" N_("Restrict to PDF version:") "\" gui-description=\"" N_("The CMYK output intent uses the document's CMYK profile. Raster images use an RGB profile from their SVG reference or embedded ICC data when available; otherwise they are assumed to be sRGB.") "\" type=\"optiongroup\" appearance=\"combo\" >\n"
                "<option value='PDF-2.0'>" N_("PDF 2.0") "</option>\n"
                "<option value='PDF-1.6-CMYK'>" N_("PDF 1.6 with CMYK output intent (requires a document CMYK output profile)") "</option>\n"
            "</param>\n"
            "<param name=\"textToPath\" gui-text=\"" N_("Text output options:") "\" type=\"optiongroup\" appearance=\"radio\">\n"
                "<option value=\"embed\">" N_("Embed fonts") "</option>\n"
                "<option value=\"paths\">" N_("Convert text to paths") "</option>\n"
                "<option value=\"LaTeX\">" N_("Omit text in PDF and create LaTeX file") "</option>\n"
            "</param>\n"
            "<param name=\"blurToBitmap\" gui-text=\"" N_("Rasterize filter effects") "\" gui-description=\"" N_("When enabled, filtered objects are rendered as RGB images with alpha at the selected resolution. When disabled, SVG filter effects are omitted from the PDF.") "\" type=\"bool\">true</param>\n"
            "<param name=\"resolution\" gui-text=\"" N_("Resolution for rasterization (dpi):") "\" gui-description=\"" N_("Resolution used for rasterized filter effects. These RGB images are not converted to the document CMYK profile.") "\" type=\"int\" min=\"1\" max=\"10000\">96</param>\n"
            "<output is_exported='true' priority='4'>\n"
                "<extension>.pdf</extension>\n"
                "<mimetype>application/pdf</mimetype>\n"
                "<filetypename>PDF (*.pdf)</filetypename>\n"
                "<filetypetooltip>PDF File</filetypetooltip>\n"
            "</output>\n"
        "</inkscape-extension>", std::make_unique<PdfOutput>());
    // clang-format on
}

} // namespace Inkscape::Extension::Internal
