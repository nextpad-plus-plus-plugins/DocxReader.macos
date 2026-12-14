#!/usr/bin/env python3
"""Generates the DOCX test fixtures: a Python port of upstream's
tests/upstream/fixtures.ps1 (the base fixtures) and corpus.ps1 (the regression
corpus, with --corpus). Same documents, same names and contents.

    python3 tests/fixtures.py <directory> [--corpus]
"""
import base64
import os
import random
import sys
import zipfile

W = 'http://schemas.openxmlformats.org/wordprocessingml/2006/main'
R = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
PKG = 'http://schemas.openxmlformats.org/package/2006/relationships'
TYPES = 'http://schemas.openxmlformats.org/package/2006/content-types'
DOC_TYPE = 'application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml'
NS = f"xmlns:w='{W}' xmlns:r='{R}'"


def write_zip(directory, name, entries):
    with zipfile.ZipFile(os.path.join(directory, name), 'w', zipfile.ZIP_DEFLATED) as z:
        for key, value in entries.items():
            info = zipfile.ZipInfo(key, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, value if isinstance(value, bytes) else value.encode('utf-8'))


def word_document(body):
    return f"<w:document {NS}><w:body>{body}</w:body></w:document>"


def word_paragraph(text):
    return f"<w:p><w:r><w:t>{text}</w:t></w:r></w:p>"


def docx_entries(xml, main_path='word/document.xml', extra_types='', extra_root=''):
    return {
        '[Content_Types].xml': f"<Types xmlns='{TYPES}'><Default Extension='rels' ContentType='application/vnd.openxmlformats-package.relationships+xml'/><Default Extension='xml' ContentType='application/xml'/><Default Extension='png' ContentType='image/png'/><Override PartName='/{main_path}' ContentType='{DOC_TYPE}'/>{extra_types}</Types>",
        '_rels/.rels': f"<Relationships xmlns='{PKG}'><Relationship Id='main' Type='{R}/officeDocument' Target='{main_path}'/>{extra_root}</Relationships>",
        main_path: xml,
    }


def base(d):
    write_zip(d, 'simple.docx', docx_entries(word_document(word_paragraph('Hello from DocxReader.'))))
    write_zip(d, 'empty.docx', docx_entries(word_document('<w:p/><w:sectPr/>')))
    czech = 'Příliš žluťoučký kůň \U0001F40E'
    write_zip(d, 'Český dokument.docx', docx_entries(word_document(word_paragraph(czech))))
    large = ''.join(word_paragraph('Line %04d %s' % (i, 'abcde ' * 30)) for i in range(6000))
    write_zip(d, 'large.docx', docx_entries(word_document(large)))

    # PowerShell here-strings have no leading or trailing newline.
    body = """<w:p><w:pPr><w:pStyle w:val='CustomTitle'/></w:pPr><w:r><w:t>A heading</w:t></w:r></w:p>
<w:p><w:pPr><w:numPr><w:ilvl w:val='0'/><w:numId w:val='5'/></w:numPr></w:pPr><w:r><w:t>Outer one</w:t></w:r></w:p>
<w:p><w:pPr><w:numPr><w:ilvl w:val='1'/><w:numId w:val='5'/></w:numPr></w:pPr><w:r><w:t>Inner one</w:t></w:r></w:p>
<w:p><w:pPr><w:numPr><w:ilvl w:val='0'/><w:numId w:val='5'/></w:numPr></w:pPr><w:r><w:t>Outer two</w:t></w:r></w:p>
<w:p><w:pPr><w:numPr><w:ilvl w:val='1'/><w:numId w:val='5'/></w:numPr></w:pPr><w:r><w:t>Inner two</w:t></w:r></w:p>
<w:p><w:pPr><w:pStyle w:val='BulletStyle'/></w:pPr><w:r><w:t>Bullet</w:t></w:r></w:p>
<w:p><w:r><w:t>Before image</w:t></w:r></w:p>
<w:p><w:r><w:t xml:space='preserve'>Left </w:t><w:drawing><wp:inline xmlns:wp='http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing'><wp:extent cx='100000' cy='100000'/><wp:docPr id='1' name='Picture 1' descr='Alternative text'/><a:graphic xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main'><a:graphicData uri='http://schemas.openxmlformats.org/drawingml/2006/picture'><pic:pic xmlns:pic='http://schemas.openxmlformats.org/drawingml/2006/picture'><pic:nvPicPr><pic:cNvPr id='0' name='original.png'/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed='img'/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:prstGeom prst='rect'><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing><w:t xml:space='preserve'> right</w:t></w:r></w:p>
<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w='3000'/><w:gridCol w:w='3000'/></w:tblGrid><w:tr><w:tc><w:p><w:r><w:t>Column A</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>Column B</w:t></w:r></w:p></w:tc></w:tr><w:tr><w:tc><w:p><w:r><w:t>one|two</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>three</w:t></w:r></w:p><w:p><w:r><w:t>four</w:t></w:r></w:p></w:tc></w:tr></w:tbl>
<w:p><w:r><w:t xml:space='preserve'>After table </w:t></w:r><w:hyperlink r:id='web'><w:r><w:t>Example</w:t></w:r></w:hyperlink><w:r><w:br/><w:t>Next line</w:t><w:br w:type='page'/><w:t>Next page</w:t><w:footnoteReference w:id='7'/><w:tab/><w:t>&lt;img src=&quot;https://example.test/i.png&quot;&gt;</w:t></w:r><w:commentRangeStart w:id='12'/><w:r><w:t>Commented</w:t></w:r><w:commentRangeEnd w:id='12'/><w:r><w:commentReference w:id='12'/></w:r></w:p>
<w:p><w:fldSimple w:instr=' HYPERLINK \\l "bookmark" '><w:r><w:t>Bookmark</w:t></w:r></w:fldSimple><w:r><w:t xml:space='preserve'> then </w:t><w:fldChar w:fldCharType='begin'/></w:r><w:r><w:instrText xml:space='preserve'> HYPERLINK "https://example.test/field" </w:instrText><w:fldChar w:fldCharType='separate'/></w:r><w:r><w:t>Field link</w:t><w:fldChar w:fldCharType='end'/></w:r></w:p>
<w:sectPr><w:headerReference w:type='default' r:id='header'/><w:footerReference w:type='default' r:id='footer'/></w:sectPr>"""
    main_parts = {
        'styles': f"<w:styles {NS}><w:style w:type='paragraph' w:styleId='BaseTitle'><w:pPr><w:outlineLvl w:val='1'/></w:pPr></w:style><w:style w:type='paragraph' w:styleId='CustomTitle'><w:basedOn w:val='BaseTitle'/></w:style><w:style w:type='paragraph' w:styleId='BulletStyle'><w:pPr><w:numPr><w:numId w:val='6'/></w:numPr></w:pPr></w:style></w:styles>",
        'numbering': f"<w:numbering {NS}><w:abstractNum w:abstractNumId='1'><w:lvl w:ilvl='0'><w:start w:val='1'/><w:numFmt w:val='decimal'/><w:lvlText w:val='%1.'/></w:lvl><w:lvl w:ilvl='1'><w:start w:val='1'/><w:numFmt w:val='lowerLetter'/><w:lvlText w:val='%1.%2)'/></w:lvl></w:abstractNum><w:abstractNum w:abstractNumId='2'><w:lvl w:ilvl='0'><w:numFmt w:val='bullet'/></w:lvl></w:abstractNum><w:num w:numId='5'><w:abstractNumId w:val='1'/><w:lvlOverride w:ilvl='0'><w:startOverride w:val='3'/></w:lvlOverride></w:num><w:num w:numId='6'><w:abstractNumId w:val='2'/></w:num></w:numbering>",
        'header': f"<w:hdr {NS}>{word_paragraph('Header text')}</w:hdr>",
        'footer': f"<w:ftr {NS}>{word_paragraph('Footer text')}</w:ftr>",
        'footnotes': f"<w:footnotes {NS}><w:footnote w:id='7'>{word_paragraph('Footnote text')}</w:footnote></w:footnotes>",
        'comments': f"<w:comments {NS}><w:comment w:id='12' w:author='Author'>{word_paragraph('Comment text')}</w:comment></w:comments>",
    }
    more_types = ''
    more_relations = ''
    for key in main_parts:
        more_types += f"<Override PartName='/content/{key}.xml' ContentType='application/vnd.openxmlformats-officedocument.wordprocessingml.{key}+xml'/>"
        more_relations += f"<Relationship Id='{key}' Type='{R}/{key}' Target='{key}.xml'/>"
    more_types += "<Override PartName='/docProps/core.xml' ContentType='application/vnd.openxmlformats-package.core-properties+xml'/>"
    meta_relation = f"<Relationship Id='core' Type='{PKG}/metadata/core-properties' Target='docProps/core.xml'/>"
    complex_ = docx_entries(word_document(body), 'content/main.xml', more_types, meta_relation)
    complex_['content/_rels/main.xml.rels'] = f"<Relationships xmlns='{PKG}'>{more_relations}<Relationship Id='img' Type='{R}/image' Target='../media/image1.png'/><Relationship Id='web' Type='{R}/hyperlink' Target='https://example.test/a?x=1&amp;y=2' TargetMode='External'/></Relationships>"
    for key, value in main_parts.items():
        complex_[f'content/{key}.xml'] = value
    complex_['docProps/core.xml'] = "<cp:coreProperties xmlns:cp='http://schemas.openxmlformats.org/package/2006/metadata/core-properties' xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:title>Test metadata</dc:title></cp:coreProperties>"
    complex_['media/image1.png'] = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jN1sAAAAASUVORK5CYII=')
    write_zip(d, 'structure.docx', complex_)

    strict_w = 'http://purl.oclc.org/ooxml/wordprocessingml/main'
    strict_r = 'http://purl.oclc.org/ooxml/officeDocument/relationships'
    strict = docx_entries(f"<document xmlns='{strict_w}'><body><p><r><t>Strict namespace</t></r></p></body></document>")
    strict['_rels/.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='root' Type='{strict_r}/officeDocument' Target='/word/document.xml'/></Relationships>"
    write_zip(d, 'strict.docx', strict)

    with open(os.path.join(d, 'corrupt.docx'), 'wb') as f:
        f.write(bytes([80, 75, 3, 4] + [0] * 20))
    write_zip(d, 'bad-xml.docx', docx_entries(f"<w:document {NS}><w:body></w:document>"))
    write_zip(d, 'dtd.docx', docx_entries('<!DOCTYPE w:document [<!ENTITY example "fixture">]>' + word_document(word_paragraph('&example;'))))
    write_zip(d, 'external-entity.docx', docx_entries('<!DOCTYPE w:document SYSTEM "urn:docxreader:test">' + word_document(word_paragraph('DTD'))))
    write_zip(d, 'xml-depth.docx', docx_entries(word_document('<w:sdt>' * 68 + '</w:sdt>' * 68)))
    write_zip(d, 'zip-limit.docx', docx_entries(word_document(word_paragraph('x' * (13 * 1024 * 1024)))))
    escape = docx_entries(word_document(word_paragraph('Ignored')))
    escape['../escape.xml'] = '<invalid/>'
    write_zip(d, 'zip-traversal.docx', escape)
    escape = docx_entries(word_document(word_paragraph('Ignored')))
    escape['_rels/.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='main' Type='{R}/officeDocument' Target='../../word/document.xml'/></Relationships>"
    write_zip(d, 'relationship-traversal.docx', escape)
    escape['_rels/.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='main' Type='{R}/officeDocument' Target='word/%2e%2e/document.xml'/></Relationships>"
    write_zip(d, 'encoded-traversal.docx', escape)


def corpus(d):
    body = "<w:p><w:pPr><w:pStyle w:val='Private'/></w:pPr><w:r><w:t>InheritedSecret</w:t></w:r><w:r><w:rPr><w:vanish w:val='0'/></w:rPr><w:t>Visible</w:t></w:r></w:p><w:p><w:r><w:rPr><w:rStyle w:val='HiddenChar'/></w:rPr><w:t>CharacterSecret</w:t></w:r><w:r><w:rPr><w:vanish/></w:rPr><w:t>DirectSecret</w:t></w:r></w:p>"
    parts = docx_entries(word_document(body))
    parts['word/_rels/document.xml.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='style' Type='{R}/styles' Target='styles.xml'/></Relationships>"
    parts['word/styles.xml'] = f"<w:styles {NS}><w:style w:type='paragraph' w:styleId='Base'><w:rPr><w:vanish/></w:rPr></w:style><w:style w:type='paragraph' w:styleId='Private'><w:basedOn w:val='Base'/></w:style><w:style w:type='character' w:styleId='HiddenChar'><w:rPr><w:vanish/></w:rPr></w:style></w:styles>"
    write_zip(d, 'visibility.docx', parts)

    hidden_run = '<w:r><w:rPr><w:vanish/></w:rPr><w:t>LabelSecret</w:t></w:r>'
    shown_run = '<w:r><w:rPr><w:vanish w:val="off"/></w:rPr><w:t>DirectVisible</w:t></w:r>'
    links = f"<w:p><w:hyperlink w:anchor='LinkSecret'>{hidden_run}</w:hyperlink><w:hyperlink w:anchor='EmptyVisible'/><w:fldSimple w:instr='HYPERLINK FieldSecret'>{hidden_run}</w:fldSimple><w:hyperlink w:anchor='MixedVisible'>{hidden_run}<w:r><w:t>PublicLabel</w:t></w:r></w:hyperlink></w:p>"
    complex_link = f"<w:p><w:r><w:fldChar w:fldCharType='begin'/><w:instrText>HYPERLINK ComplexSecret</w:instrText><w:fldChar w:fldCharType='separate'/></w:r>{hidden_run}<w:r><w:fldChar w:fldCharType='end'/></w:r></w:p>"
    nested = f"<w:tbl><w:tblPr><w:tblStyle w:val='Public'/></w:tblPr><w:tr><w:tc>{word_paragraph('NestedVisible')}</w:tc></w:tr></w:tbl>"
    table = f"<w:tbl><w:tr><w:tc><w:sdt><w:sdtContent><w:p><w:r><w:t>DefaultSecret</w:t></w:r>{shown_run}</w:p></w:sdtContent></w:sdt>{nested}</w:tc></w:tr></w:tbl>"
    conditional = f"<w:tbl><w:tblPr><w:tblStyle w:val='Regions'/><w:tblLook w:val='04A0'/></w:tblPr><w:tr><w:tc>{word_paragraph('CornerVisible')}</w:tc><w:tc>{word_paragraph('HeaderSecret')}</w:tc></w:tr><w:tr><w:tc>{word_paragraph('BandSecret')}</w:tc><w:tc>{word_paragraph('OtherBandSecret')}</w:tc></w:tr><w:tr><w:tc>{word_paragraph('SecondBandVisible')}</w:tc></w:tr></w:tbl>"
    parts['word/document.xml'] = word_document(links + complex_link + table + conditional + word_paragraph('OutsideVisible'))
    table_styles = """<w:style w:type="table" w:styleId="Base"><w:rPr><w:vanish/></w:rPr></w:style>
<w:style w:type="table" w:styleId="Derived" w:default="1"><w:basedOn w:val="Base"/></w:style>
<w:style w:type="table" w:styleId="Public"><w:basedOn w:val="Derived"/><w:rPr><w:vanish w:val="0"/></w:rPr></w:style>
<w:style w:type="table" w:styleId="Header"><w:tblStylePr w:type="firstRow"><w:rPr><w:vanish/></w:rPr></w:tblStylePr><w:tblStylePr w:type="band1Horz"><w:rPr><w:vanish/></w:rPr></w:tblStylePr></w:style>
<w:style w:type="table" w:styleId="Regions"><w:basedOn w:val="Header"/><w:tblStylePr w:type="nwCell"><w:rPr><w:vanish w:val="false"/></w:rPr></w:tblStylePr></w:style>"""
    parts['word/styles.xml'] = f"<w:styles {NS}>{table_styles}</w:styles>"
    write_zip(d, 'table-visibility.docx', parts)
    parts['word/styles.xml'] = f"<w:styles {NS}><w:style w:type='table' w:default='1' w:styleId='Loop'><w:basedOn w:val='Loop'/></w:style></w:styles>"
    write_zip(d, 'table-cycle.docx', parts)

    parts['word/styles.xml'] = f"<w:styles {NS}><w:docDefaults><w:rPrDefault><w:rPr><w:vanish/></w:rPr></w:rPrDefault></w:docDefaults>{table_styles}<w:style w:type='paragraph' w:styleId='Flip'><w:rPr><w:vanish/></w:rPr></w:style><w:style w:type='character' w:styleId='FlipChar'><w:rPr><w:vanish/></w:rPr></w:style></w:styles>"
    flip = "<w:p><w:pPr><w:pStyle w:val='Flip'/></w:pPr><w:r><w:t>ParagraphSecret</w:t></w:r><w:r><w:rPr><w:rStyle w:val='FlipChar'/></w:rPr><w:t>CharacterVisible</w:t></w:r></w:p>"
    parts['word/document.xml'] = word_document(f"<w:tbl><w:tblPr><w:tblStyle w:val='Public'/></w:tblPr><w:tr><w:tc>{word_paragraph('TableVisible')}{flip}</w:tc></w:tr></w:tbl>" + word_paragraph('DocumentSecret'))
    write_zip(d, 'style-precedence.docx', parts)

    def test_field(first, second, label):
        return f"<w:p><w:r><w:fldChar w:fldCharType='begin'/><w:instrText>{first}</w:instrText><w:instrText>{second}</w:instrText><w:fldChar w:fldCharType='separate'/><w:t>{label}</w:t><w:fldChar w:fldCharType='end'/></w:r></w:p>"
    command = 'HYPERLINK https://example.test/boundary'
    padding = ' ' * (8192 - len(command))
    fields = test_field(command, padding, 'Exact') + test_field(command, padding + ' ', 'Over') + test_field(' ' * 8193, command, 'FirstOver')
    write_zip(d, 'field-length.docx', docx_entries(word_document(fields)))

    first_section = "<w:p><w:pPr><w:sectPr><w:headerReference w:type='default' r:id='h'/></w:sectPr></w:pPr></w:p>"
    parts = docx_entries(word_document(first_section + word_paragraph('SectionTwo') + '<w:sectPr/>'))
    parts['word/_rels/document.xml.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='h' Type='{R}/header' Target='header.xml'/></Relationships>"
    parts['word/header.xml'] = f"<w:hdr {NS}>{word_paragraph('RepeatedHeader')}</w:hdr>"
    write_zip(d, 'headers.docx', parts)

    section_break = '<w:p><w:pPr><w:sectPr/></w:pPr></w:p>'
    write_zip(d, 'sections-limit.docx', docx_entries(word_document(section_break * 2048 + word_paragraph('Tail'))))
    wide_row = '<w:tc><w:p/></w:tc>' * 129
    write_zip(d, 'columns-limit.docx', docx_entries(word_document(f"<w:tbl><w:tr>{wide_row}</w:tr></w:tbl>")))

    lists = docx_entries(word_document("<w:p><w:pPr><w:numPr><w:numId w:val='32'/></w:numPr></w:pPr><w:r><w:t>Shared</w:t></w:r></w:p>"))
    lists['word/_rels/document.xml.rels'] = f"<Relationships xmlns='{PKG}'><Relationship Id='n' Type='{R}/numbering' Target='numbering.xml'/></Relationships>"
    instances = ''.join(f"<w:num w:numId='{i}'><w:abstractNumId w:val='1'/></w:num>" for i in range(1, 33))
    lists['word/numbering.xml'] = f"<w:numbering {NS}><w:abstractNum w:abstractNumId='1'><w:lvl w:ilvl='0'><w:start w:val='4'/></w:lvl></w:abstractNum>{instances}</w:numbering>"
    write_zip(d, 'shared.docx', lists)

    # A valid ZIP comment is opaque: the XML and directory stay unchanged.
    comment = b'ordinary archive comment'
    raw = bytearray(open(os.path.join(d, 'shared.docx'), 'rb').read())
    raw[-2] = len(comment)
    with open(os.path.join(d, 'comment.docx'), 'wb') as f:
        f.write(bytes(raw) + comment)

    # Bounded structure-aware generated documents with an independent plain-text oracle.
    rnd = random.Random(101)
    for i in range(128):
        paragraphs = []
        for _ in range(2 + i % 11):
            value = 'Word-%d' % rnd.randrange(1000000)
            run = f"<w:r><w:t>{value}</w:t></w:r>"
            if rnd.randrange(2):
                run = f"<w:ins>{run}</w:ins>"
            paragraphs.append((f"<w:p>{run}</w:p>", value))
        stem = 'generated-%03d' % i
        write_zip(d, stem + '.docx', docx_entries(word_document(''.join(x for x, _ in paragraphs))))
        with open(os.path.join(d, stem + '.txt'), 'w', encoding='utf-8', newline='') as f:
            f.write('\n\n'.join(t for _, t in paragraphs) + '\n')


def port(d):
    """Cases where libxml2 could behave differently from XmlLite (macOS port)."""
    mc = 'http://schemas.openxmlformats.org/markup-compatibility/2006'
    wps = 'http://schemas.microsoft.com/office/word/2010/wordprocessingShape'

    def alternate(requires, declare_on_choice=''):
        return (f"<mc:AlternateContent xmlns:mc='{mc}'><mc:Choice Requires='{requires}'{declare_on_choice}>"
                f"{word_paragraph('ChoiceText')}</mc:Choice><mc:Fallback>{word_paragraph('FallbackText')}"
                f"</mc:Fallback></mc:AlternateContent>")
    root = f"<w:document {NS} xmlns:wps='{wps}' xmlns:other='urn:unknown'><w:body>"
    # Requires prefix declared on the root, unknown namespace, and declared locally on the Choice.
    write_zip(d, 'choice-root.docx', docx_entries(root + alternate('wps') + '</w:body></w:document>'))
    write_zip(d, 'choice-unknown.docx', docx_entries(root + alternate('other') + '</w:body></w:document>'))
    write_zip(d, 'choice-local.docx', docx_entries(word_document(alternate('loc', f" xmlns:loc='{wps}'"))))
    # A UTF-16 part with a BOM, CDATA text, whitespace-only runs, invalid UTF-8.
    utf16 = ('\ufeff' + "<?xml version='1.0' encoding='UTF-16'?>" + word_document(word_paragraph('Sixteen \u017elu\u0165ou\u010dk\u00fd'))).encode('utf-16-le')
    write_zip(d, 'utf16.docx', docx_entries(utf16))
    cdata = word_document("<w:p><w:r><w:t><![CDATA[Cdata <kept> & text]]></w:t></w:r></w:p>"
                          "<w:p><w:r><w:t xml:space='preserve'>A</w:t><w:t xml:space='preserve'>   </w:t><w:t>B</w:t></w:r></w:p>")
    write_zip(d, 'cdata.docx', docx_entries(cdata))
    write_zip(d, 'bad-utf8.docx', docx_entries(word_document(word_paragraph('ok')).encode('utf-8').replace(b'ok', b'o\xffk')))


if __name__ == '__main__':
    directory = os.path.abspath(sys.argv[1])
    os.makedirs(directory, exist_ok=True)
    if '--corpus' in sys.argv[2:]:
        corpus(directory)
    elif '--port' in sys.argv[2:]:
        port(directory)
    else:
        base(directory)
