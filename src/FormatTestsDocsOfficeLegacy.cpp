// FormatTestsDocsOfficeLegacy.cpp — Stage 15 self-tests of what office files need beyond their plain content:
// number formats, code pages and hidden sheets of Excel 97-2003 and 5.0/95 workbooks; the texts a Word document
// holds beside its body (headers, footers, notes, comments, title and author); files that need a password;
// templates; and office files that carry the extension of another format of the family.
// The samples come from tools/generate_samples_office_legacy.py.
#include "SelfTestCommon.h"
#include "SpreadsheetDocViewer.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

// A sample of testdata/docs as the document viewer reads it
struct Sample {
    ParsedOfficeDocument doc;
    bool read = false;

    explicit Sample(const std::wstring& path) { read = SpreadsheetDocViewer::InspectOfficeFile(path, doc) && doc.valid; }

    bool HasCell(std::wstring_view text) const {
        for (const auto& s : doc.sheets) {
            for (const auto& r : s.rows) {
                for (const auto& c : r) {
                    if (c == text) return true;
                }
            }
        }
        return false;
    }
    bool HasSheet(std::wstring_view name) const {
        for (const auto& s : doc.sheets) {
            if (s.name == name) return true;
        }
        return false;
    }
    // Index of the first paragraph at or after `from` that holds `text`; npos when there is none
    size_t Paragraph(std::wstring_view text, size_t from = 0) const {
        for (size_t i = from; i < doc.paragraphs.size(); ++i) {
            if (doc.paragraphs[i].text.find(text) != std::wstring::npos) return i;
        }
        return std::wstring::npos;
    }
    bool HasParagraph(std::wstring_view text) const { return Paragraph(text) != std::wstring::npos; }
    // A heading and, right after it, a paragraph holding `text`
    bool HasSection(std::wstring_view heading, std::wstring_view text) const {
        for (size_t i = 0; i + 1 < doc.paragraphs.size(); ++i) {
            if (doc.paragraphs[i].headingLevel > 0 && doc.paragraphs[i].text == heading &&
                doc.paragraphs[i + 1].text.find(text) != std::wstring::npos) return true;
        }
        return false;
    }
    bool TitleHas(std::wstring_view text) const { return doc.formatTitle.find(text) != std::wstring::npos; }

    // What was read, for the report of a failed test
    std::wstring Described() const {
        std::wstring out = read ? doc.formatTitle : L"(not read) " + doc.formatTitle;
        for (const auto& s : doc.sheets) {
            out += L" || sheet " + s.name + L":";
            for (size_t r = 0; r < s.rows.size() && r < 4; ++r) {
                for (const auto& c : s.rows[r]) out += L" [" + c + L"]";
            }
        }
        for (size_t i = 0; i < doc.paragraphs.size() && i < 24; ++i) out += L" | " + doc.paragraphs[i].text;
        return out.substr(0, 900);
    }
};

void TestLegacyWorkbooks(TestCounter& tc, const std::wstring& dir) {
    const Sample book(dir + L"\\office_xls_dates_percent_hidden_sheet.xls");
    tc.Record(book.read && book.doc.sheets.size() == 3 && book.TitleHas(L"BIFF8"),
              L"Stage15.Docs.OfficeLegacy.Xls_ThreeSheets", book.Described());
    // 45000 is 15 March 2023: once with the built-in date format, once with the custom format yyyy-mm-dd
    size_t dates = 0;
    for (const auto& s : book.doc.sheets) {
        for (const auto& r : s.rows) {
            for (const auto& c : r) dates += (c == L"2023-03-15") ? 1 : 0;
        }
    }
    tc.Record(dates == 2 && !book.HasCell(L"45000"), L"Stage15.Docs.OfficeLegacy.Xls_DateSerialsShownAsDates", book.Described());
    tc.Record(book.HasCell(L"2023-03-15 18:00"), L"Stage15.Docs.OfficeLegacy.Xls_DateWithTime", book.Described());
    tc.Record(book.HasCell(L"42.50%") && !book.HasCell(L"0.425"), L"Stage15.Docs.OfficeLegacy.Xls_Percentage", book.Described());
    tc.Record(book.HasCell(L"Numer faktury") && book.HasCell(L"Zażółć gęślą jaźń") && book.HasCell(L"Pogrubione") &&
              book.HasCell(L"Łódź, etykieta"), L"Stage15.Docs.OfficeLegacy.Xls_Texts", book.Described());
    tc.Record(book.HasCell(L"123.45") && book.HasCell(L"678") && book.HasCell(L"2469"),
              L"Stage15.Docs.OfficeLegacy.Xls_NumbersWithoutAFormatUnchanged", book.Described());
    tc.Record(book.HasCell(L"77720000"), L"Stage15.Docs.OfficeLegacy.Xls_Row20001Kept", book.Described());
    tc.Record(book.HasSheet(L"Ukryty [Hidden]") && book.HasSheet(L"Faktury") && book.HasSheet(L"Drugi ąę"),
              L"Stage15.Docs.OfficeLegacy.Xls_HiddenSheetMarked", book.Described());

    const Sample from1904(dir + L"\\office_xls_dates_from_1904.xls");
    tc.Record(from1904.read && from1904.HasCell(L"2027-03-16") && !from1904.HasCell(L"2023-03-15"),
              L"Stage15.Docs.OfficeLegacy.Xls_DatesCountedFrom1904", from1904.Described());

    const Sample excel95(dir + L"\\office_xls_excel95_polish_cp1250.xls");
    tc.Record(excel95.read && excel95.HasSheet(L"Arkusz ąę") && excel95.HasCell(L"Opis: Zażółć gęślą jaźń") &&
              excel95.HasCell(L"Łódź") && excel95.HasCell(L"1.5"),
              L"Stage15.Docs.OfficeLegacy.Xls_Excel95TextInItsCodePage", excel95.Described());

    const Sample locked(dir + L"\\office_xls_password_protected.xls");
    tc.Record(locked.read && locked.TitleHas(L"password-protected") && !locked.HasCell(L"Numer faktury"),
              L"Stage15.Docs.OfficeLegacy.Xls_PasswordSaid", locked.Described());
}

void TestWordSideTexts(TestCounter& tc, const std::wstring& dir, const std::wstring& work) {
    const std::wstring docxPath = dir + L"\\office_docx_notes_headers_comments.docx";
    const Sample docx(docxPath);
    tc.Record(docx.read && !docx.doc.paragraphs.empty() && docx.doc.paragraphs[0].text == L"Umowa najmu lokalu" &&
              docx.doc.paragraphs[0].headingLevel == 1 && docx.HasParagraph(L"Wynajmujący oddaje lokal w Łodzi"),
              L"Stage15.Docs.OfficeLegacy.Docx_BodyComesFirst", docx.Described());
    tc.Record(docx.HasSection(L"Header", L"Kancelaria Nowak i Wspólnicy") && docx.HasSection(L"Footer", L"Strona umowy"),
              L"Stage15.Docs.OfficeLegacy.Docx_HeaderAndFooter", docx.Described());
    // Two header parts with one text: shown once
    const size_t firstHeader = docx.Paragraph(L"Kancelaria Nowak");
    tc.Record(firstHeader != std::wstring::npos && docx.Paragraph(L"Kancelaria Nowak", firstHeader + 1) == std::wstring::npos,
              L"Stage15.Docs.OfficeLegacy.Docx_RepeatedHeaderShownOnce", docx.Described());
    tc.Record(docx.HasSection(L"Footnotes", L"czynsz płatny do dziesiątego") && docx.HasSection(L"Endnotes", L"wzór protokołu"),
              L"Stage15.Docs.OfficeLegacy.Docx_FootnoteAndEndnote", docx.Described());
    tc.Record(!docx.HasParagraph(L"kreska"), L"Stage15.Docs.OfficeLegacy.Docx_NoteSeparatorsAreNotNotes", docx.Described());
    tc.Record(docx.HasSection(L"Comments", L"Anna Recenzent: Proszę sprawdzić adres lokalu"),
              L"Stage15.Docs.OfficeLegacy.Docx_CommentWithItsAuthor", docx.Described());
    tc.Record(docx.HasSection(L"Document properties", L"Title: Umowa najmu 2026") && docx.HasParagraph(L"Author: Jan Kowalski"),
              L"Stage15.Docs.OfficeLegacy.Docx_TitleAndAuthor", docx.Described());
    tc.Record(docx.Paragraph(L"Ostatni akapit umowy") < docx.Paragraph(L"Kancelaria Nowak"),
              L"Stage15.Docs.OfficeLegacy.Docx_SideTextsAfterTheBody", docx.Described());

    // The same package under the other extensions of the family names itself after them
    const struct { const wchar_t* ext; const wchar_t* title; } kNames[] = {
        { L".docm", L"Macro-Enabled Document (.docm)" }, { L".dotx", L"Template (.dotx)" }, { L".dotm", L"Macro-Enabled Template (.dotm)" } };
    for (const auto& n : kNames) {
        const std::wstring copy = work + L"\\umowa" + n.ext;
        CopyFileW(docxPath.c_str(), copy.c_str(), FALSE);
        const Sample named(copy);
        tc.Record(named.read && named.TitleHas(n.title) && named.HasParagraph(L"Umowa najmu lokalu"),
                  (std::wstring(L"Stage15.Docs.OfficeLegacy.Docx_TitleNames") + n.ext).c_str(), named.Described());
        DeleteFileW(copy.c_str());
    }

    const Sample word97(dir + L"\\office_doc_word97_footnote_header.doc");
    tc.Record(word97.read && word97.HasParagraph(L"Regulamin biblioteki") && word97.HasParagraph(L"\u201cwypozycza\u201d") &&
              word97.HasParagraph(L"Tekst w Unicode: Zażółć gęślą jaźń") && word97.HasParagraph(L"Ostatni akapit tresci"),
              L"Stage15.Docs.OfficeLegacy.Doc97_Body", word97.Described());
    tc.Record(word97.HasParagraph(L"widoczny odsylacz") && !word97.HasParagraph(L"HYPERLINK") && word97.HasParagraph(L"Tytul | Autor"),
              L"Stage15.Docs.OfficeLegacy.Doc97_FieldResultAndTableRow", word97.Described());
    tc.Record(word97.HasSection(L"Footnotes", L"Przypis dolny o regulaminie"),
              L"Stage15.Docs.OfficeLegacy.Doc97_Footnote", word97.Described());
    tc.Record(word97.HasSection(L"Headers and footers", L"Naglowek strony") && word97.HasParagraph(L"Stopka strony"),
              L"Stage15.Docs.OfficeLegacy.Doc97_HeaderAndFooter", word97.Described());
    tc.Record(word97.Paragraph(L"Ostatni akapit tresci") < word97.Paragraph(L"Przypis dolny"),
              L"Stage15.Docs.OfficeLegacy.Doc97_SideTextsAfterTheBody", word97.Described());

    const Sample word6(dir + L"\\office_doc_word6_polish_cp1250.doc");
    tc.Record(word6.read && word6.TitleHas(L"6.0/95") && word6.HasParagraph(L"Sprawozdanie roczne") &&
              word6.HasParagraph(L"Zażółć gęślą jaźń w Łodzi"),
              L"Stage15.Docs.OfficeLegacy.Doc6_PolishTextInItsCodePage", word6.Described());
}

void TestPasswordsTemplatesAndWrongExtensions(TestCounter& tc, const std::wstring& dir) {
    // A file that needs a password says so, instead of being turned down as damaged
    const struct { const wchar_t* file; const wchar_t* test; } kLocked[] = {
        { L"office_doc_password_protected.doc",   L"Stage15.Docs.OfficeLegacy.Password_Doc" },
        { L"office_docx_password_protected.docx", L"Stage15.Docs.OfficeLegacy.Password_Docx" },
        { L"office_odt_password_protected.odt",   L"Stage15.Docs.OfficeLegacy.Password_Odt" },
    };
    for (const auto& k : kLocked) {
        const Sample locked(dir + L"\\" + k.file);
        tc.Record(locked.read && locked.TitleHas(L"password-protected") && locked.doc.paragraphs.size() == 1 &&
                  locked.HasParagraph(L"password") && !locked.HasParagraph(L"Regulamin"), k.test, locked.Described());
    }

    const Sample xlt(dir + L"\\office_workbook_template.xlt");
    tc.Record(xlt.read && xlt.HasCell(L"Numer faktury") && xlt.HasCell(L"2023-03-15"),
              L"Stage15.Docs.OfficeLegacy.Template_Xlt", xlt.Described());
    const Sample xltm(dir + L"\\office_macro_template.xltm");
    tc.Record(xltm.read && xltm.HasSheet(L"Cennik") && xltm.HasCell(L"Śruba M8 ocynkowana") && xltm.HasCell(L"12.5"),
              L"Stage15.Docs.OfficeLegacy.Template_Xltm", xltm.Described());
    const Sample ots(dir + L"\\office_budget_template.ots");
    tc.Record(ots.read && ots.HasSheet(L"Budżet") && ots.HasCell(L"Pozycja budżetu") && ots.HasCell(L"Kwota w złotych"),
              L"Stage15.Docs.OfficeLegacy.Template_Ots", ots.Described());

    // The content decides, not the extension
    const Sample xlsxAsXls(dir + L"\\office_xlsx_content_named.xls");
    tc.Record(xlsxAsXls.read && xlsxAsXls.HasCell(L"Śruba M8 ocynkowana"),
              L"Stage15.Docs.OfficeLegacy.WrongExtension_XlsxNamedXls", xlsxAsXls.Described());
    const Sample xlsAsCsv(dir + L"\\office_xls_content_named.csv");
    tc.Record(xlsAsCsv.read && xlsAsCsv.doc.sheets.size() == 3 && xlsAsCsv.HasCell(L"Numer faktury") && xlsAsCsv.HasCell(L"42.50%"),
              L"Stage15.Docs.OfficeLegacy.WrongExtension_XlsNamedCsv", xlsAsCsv.Described());
    const Sample tabsAsXls(dir + L"\\office_tab_text_named.xls");
    tc.Record(tabsAsXls.read && tabsAsXls.HasCell(L"Przelew za czynsz") && tabsAsXls.HasCell(L"1250,00"),
              L"Stage15.Docs.OfficeLegacy.WrongExtension_TabTextNamedXls", tabsAsXls.Described());
    const Sample docAsRtf(dir + L"\\office_doc_content_named.rtf");
    tc.Record(docAsRtf.read && docAsRtf.HasParagraph(L"Regulamin biblioteki") && docAsRtf.HasParagraph(L"Zażółć gęślą jaźń"),
              L"Stage15.Docs.OfficeLegacy.WrongExtension_DocNamedRtf", docAsRtf.Described());
    const Sample docxAsDoc(dir + L"\\office_docx_content_named.doc");
    tc.Record(docxAsDoc.read && docxAsDoc.HasParagraph(L"Umowa najmu lokalu") && docxAsDoc.HasSection(L"Footnotes", L"czynsz"),
              L"Stage15.Docs.OfficeLegacy.WrongExtension_DocxNamedDoc", docxAsDoc.Described());
}

} // namespace

void RunFormatTestsDocsOfficeLegacy(TestCounter& tc) {
    const std::wstring dir = TestDataDir() + L"\\docs";
    const std::wstring work = ScratchTestDir() + L"\\fmt_docs_office_legacy";
    CreateDirectoryW(work.c_str(), nullptr);
    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    TestLegacyWorkbooks(tc, dir);
    TestWordSideTexts(tc, dir, work);
    TestPasswordsTemplatesAndWrongExtensions(tc, dir);

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Docs.OfficeLegacy.ZeroReaderFaults");
    RemoveDirectoryW(work.c_str());
}

} // namespace Explorer2::SelfTestSuite
