#include "languages.h"

#include "settings.h"
#include "tools.h"

#include <QFileInfo>
#include <QHash>
#include <QProcess>

namespace {

using Grammar = LanguageInfo::Grammar;

QStringList words(const char *text)
{
    return QString::fromLatin1(text).split(u' ', Qt::SkipEmptyParts);
}

// Languages with // and /* */ comments.
LanguageInfo cLike(const char *id, const char *name, const char *suffixes, const char *server, const char *keywords)
{
    LanguageInfo l;
    l.id = QString::fromLatin1(id);
    l.name = QString::fromLatin1(name);
    l.grammar = Grammar::Generic;
    l.suffixes = words(suffixes);
    l.lineComment = QStringLiteral("//");
    l.blockOpen = QStringLiteral("/*");
    l.blockClose = QStringLiteral("*/");
    l.server = QString::fromLatin1(server);
    l.keywords = words(keywords);
    return l;
}

// Languages with # comments.
LanguageInfo hashLike(const char *id, const char *name, const char *suffixes, const char *server, const char *keywords)
{
    LanguageInfo l = cLike(id, name, suffixes, server, keywords);
    l.lineComment = QStringLiteral("#");
    l.blockOpen.clear();
    l.blockClose.clear();
    return l;
}

LanguageInfo special(Grammar grammar, const char *id, const char *name, const char *suffixes, const char *server = "")
{
    LanguageInfo l;
    l.id = QString::fromLatin1(id);
    l.name = QString::fromLatin1(name);
    l.grammar = grammar;
    l.suffixes = words(suffixes);
    l.server = QString::fromLatin1(server);
    return l;
}

const char kJavaScript[] =
    "as async await break case catch class const continue debugger default delete do else export extends false "
    "finally for from function get if import in instanceof let new null of return set static super switch this "
    "throw true try typeof undefined var void while with yield";
const char kTypeScript[] =
    "abstract any as asserts async await bigint boolean break case catch class const continue debugger declare "
    "default delete do else enum export extends false finally for from function get if implements import in infer "
    "instanceof interface is keyof let namespace never new null number object of private protected public readonly "
    "return satisfies set static string super switch symbol this throw true try type typeof undefined unique "
    "unknown var void while with yield";
const char kCpp[] =
    "alignas alignof asm auto bool break case catch char class concept const consteval constexpr constinit "
    "const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum "
    "explicit export extern false final float for friend goto if inline int long mutable namespace new noexcept "
    "nullptr operator override private protected public register reinterpret_cast requires return short signed "
    "sizeof static static_assert static_cast struct switch template this throw true try typedef typeid typename "
    "union unsigned using virtual void volatile wchar_t while #include #define #if #ifdef #ifndef #else #elif "
    "#endif #pragma #undef #error";

QList<LanguageInfo> build()
{
    QList<LanguageInfo> out;

    LanguageInfo dart = special(Grammar::Dart, "dart", "Dart", "dart", "dart");
    dart.lineComment = QStringLiteral("//");
    dart.interpreter = QStringLiteral("dart");
    out << dart;

    for (LanguageInfo l : {cLike("javascript", "JavaScript", "js mjs cjs", "typescript", kJavaScript),
                           cLike("javascriptreact", "JavaScript React", "jsx", "typescript", kJavaScript),
                           cLike("typescript", "TypeScript", "ts mts cts", "typescript", kTypeScript),
                           cLike("typescriptreact", "TypeScript React", "tsx", "typescript", kTypeScript)}) {
        l.multilineQuotes = QStringLiteral("`");
        if (!l.id.endsWith(u"react"))
            l.interpreter = QStringLiteral("node");
        out << l;
    }

    LanguageInfo python = hashLike("python", "Python", "py pyi pyw", "python",
        "False None True and as assert async await break case class continue def del elif else except finally for "
        "from global if import in is lambda match nonlocal not or pass raise return self try while with yield");
    python.interpreter = QStringLiteral("python");
    out << python;

    out << cLike("rust", "Rust", "rs", "rust",
        "as async await bool break char const continue crate dyn else enum extern f32 f64 false fn for i128 i16 i32 "
        "i64 i8 if impl in isize let loop match mod move mut pub ref return self static str struct super trait true "
        "type u128 u16 u32 u64 u8 union unsafe use usize where while");
    LanguageInfo go = cLike("go", "Go", "go", "go",
        "any bool break byte case chan complex128 complex64 const continue default defer else error fallthrough "
        "false float32 float64 for func go goto if import int int16 int32 int64 int8 interface iota map nil package "
        "range return rune select string struct switch true type uint uint16 uint32 uint64 uint8 uintptr var");
    go.multilineQuotes = QStringLiteral("`");
    out << go;
    out << cLike("c", "C", "c", "clangd", kCpp);
    out << cLike("cpp", "C++", "cpp cc cxx h hh hpp hxx ipp inl", "clangd", kCpp);
    out << cLike("java", "Java", "java", "java",
        "abstract assert boolean break byte case catch char class const continue default do double else enum extends "
        "false final finally float for if implements import instanceof int interface long native new null package "
        "permits private protected public record return sealed short static strictfp super switch synchronized this "
        "throw throws transient true try var void volatile while yield");
    out << cLike("kotlin", "Kotlin", "kt kts", "kotlin",
        "abstract as break by catch class companion const constructor continue data do else enum external false "
        "final finally for fun if import in infix init inline inner interface internal is it lateinit null object "
        "open operator out override package private protected public return sealed super suspend tailrec this throw "
        "true try typealias val var vararg when where while");
    out << cLike("swift", "Swift", "swift", "swift",
        "actor as associatedtype async await break case catch class continue default defer deinit do else enum "
        "extension fallthrough false fileprivate final for func guard if import in init inout internal is lazy let "
        "mutating nil open operator override private protocol public repeat rethrows return self some static struct "
        "subscript super switch throw throws true try typealias var weak where while");
    out << cLike("csharp", "C#", "cs", "csharp",
        "abstract as async await base bool break byte case catch char checked class const continue decimal default "
        "delegate do double else enum event explicit extern false finally fixed float for foreach get if implicit "
        "in init int interface internal is lock long namespace new null object operator out override params private "
        "protected public readonly record ref required return sbyte sealed set short sizeof static string struct "
        "switch this throw true try typeof uint ulong unchecked unsafe ushort using var virtual void volatile when "
        "where while yield");
    LanguageInfo php = cLike("php", "PHP", "php", "php",
        "abstract and array as break callable case catch class clone const continue declare default do echo else "
        "elseif empty enum extends false final finally fn for foreach function global if implements include "
        "instanceof interface isset match namespace new null or print private protected public readonly require "
        "require_once return static switch this throw trait true try unset use var while yield");
    php.interpreter = QStringLiteral("php");
    out << php;
    LanguageInfo ruby = hashLike("ruby", "Ruby", "rb rake gemspec", "ruby",
        "alias and begin break case class def defined? do else elsif end ensure false for if in module next nil not "
        "or private protected public redo require require_relative rescue retry return self super then true undef "
        "unless until when while yield attr_accessor attr_reader attr_writer");
    ruby.fileNames = {QStringLiteral("Gemfile"), QStringLiteral("Rakefile")};
    ruby.interpreter = QStringLiteral("ruby");
    out << ruby;
    LanguageInfo shell = hashLike("shellscript", "Shell", "sh bash zsh", "bash",
        "case do done elif else esac exit export fi for function if in local readonly return set shift source then "
        "trap unset until while");
    shell.fileNames = {QStringLiteral("PKGBUILD"), QStringLiteral(".bashrc"), QStringLiteral(".zshrc")};
    shell.multilineQuotes = QStringLiteral("'\"");
    shell.interpreter = QStringLiteral("bash");
    out << shell;
    LanguageInfo lua = hashLike("lua", "Lua", "lua", "lua",
        "and break do else elseif end false for function goto if in local nil not or repeat return then true until "
        "while");
    lua.lineComment = QStringLiteral("--");
    lua.blockOpen = QStringLiteral("--[[");
    lua.blockClose = QStringLiteral("]]");
    lua.interpreter = QStringLiteral("lua");
    out << lua;
    LanguageInfo zig = cLike("zig", "Zig", "zig zon", "zig",
        "align allowzero and anyerror anytype asm bool break catch comptime const continue defer else enum errdefer "
        "error export extern false fn for if inline noreturn null or orelse packed pub return struct switch test "
        "threadlocal true try type undefined union unreachable usize var void volatile while");
    zig.blockOpen.clear();
    zig.blockClose.clear();
    out << zig;
    LanguageInfo sql = cLike("sql", "SQL", "sql", "",
        "ADD ALL ALTER AND AS ASC BEGIN BETWEEN BY CASE COMMIT CREATE DEFAULT DELETE DESC DISTINCT DROP ELSE END "
        "EXISTS FOREIGN FROM GROUP HAVING IN INDEX INNER INSERT INTO IS JOIN KEY LEFT LIKE LIMIT NOT NULL ON OR "
        "ORDER OUTER PRIMARY REFERENCES RIGHT SELECT SET TABLE THEN UNION UNIQUE UPDATE VALUES VIEW WHEN WHERE WITH");
    sql.lineComment = QStringLiteral("--");
    out << sql;
    LanguageInfo css = cLike("css", "CSS", "css", "css", "!important @import @media @keyframes @font-face @supports");
    css.lineComment.clear();
    out << css;
    out << cLike("scss", "SCSS", "scss", "css", "!important @import @media @use @mixin @include @extend @if @else @each");
    LanguageInfo cmake = hashLike("cmake", "CMake", "cmake", "",
        "else elseif endforeach endfunction endif endmacro endwhile foreach function if include macro message "
        "project return set while");
    cmake.fileNames = {QStringLiteral("CMakeLists.txt")};
    out << cmake;
    LanguageInfo make = hashLike("makefile", "Makefile", "mk", "", "define else endef endif ifdef ifeq ifndef ifneq include");
    make.fileNames = {QStringLiteral("Makefile"), QStringLiteral("makefile"), QStringLiteral("GNUmakefile")};
    out << make;
    LanguageInfo docker = hashLike("dockerfile", "Dockerfile", "dockerfile", "",
        "ADD ARG AS CMD COPY ENTRYPOINT ENV EXPOSE FROM HEALTHCHECK LABEL RUN SHELL USER VOLUME WORKDIR");
    docker.fileNames = {QStringLiteral("Dockerfile"), QStringLiteral("Containerfile")};
    out << docker;
    LanguageInfo toml = hashLike("toml", "TOML", "toml", "toml", "true false");
    toml.fileNames = {QStringLiteral("Cargo.lock")};
    out << toml;
    out << hashLike("properties", "Properties", "properties ini cfg conf env", "", "true false");

    LanguageInfo yaml = special(Grammar::Yaml, "yaml", "YAML", "yaml yml", "yaml");
    yaml.lineComment = QStringLiteral("#");
    yaml.fileNames = {QStringLiteral("pubspec.lock")};
    out << yaml;
    LanguageInfo json = special(Grammar::Json, "json", "JSON", "json arb webmanifest", "json");
    out << json;
    json = special(Grammar::Json, "jsonc", "JSON with comments", "jsonc", "json");
    json.lineComment = QStringLiteral("//");
    json.fileNames = {QStringLiteral("tsconfig.json"), QStringLiteral("jsconfig.json")};
    out << json;
    out << special(Grammar::Xml, "html", "HTML", "html htm", "html");
    out << special(Grammar::Xml, "vue", "Vue", "vue") << special(Grammar::Xml, "svelte", "Svelte", "svelte", "svelte");
    out << special(Grammar::Xml, "xml", "XML", "xml plist svg xaml csproj ui qrc");
    out << special(Grammar::Markdown, "markdown", "Markdown", "md markdown");
    return out;
}

ServerInfo server(const char *key, const char *name, std::initializer_list<const char *> commands, const char *hint)
{
    ServerInfo s{QString::fromLatin1(key), QString::fromLatin1(name), {}, QString::fromLatin1(hint)};
    for (const char *command : commands)
        s.commands << words(command);
    return s;
}

QString configKey()
{
    return QStringLiteral("languageServers");
}

} // namespace

namespace Languages {

const QList<LanguageInfo> &all()
{
    static const QList<LanguageInfo> list = build();
    return list;
}

const LanguageInfo *forFile(const QString &path)
{
    struct Index {
        QHash<QString, const LanguageInfo *> names, suffixes;
        LanguageInfo plain;
        Index()
        {
            plain.id = QStringLiteral("plaintext");
            plain.name = QStringLiteral("Plain text");
            for (const LanguageInfo &l : all()) {
                for (const QString &name : l.fileNames)
                    names[name] = &l;
                for (const QString &suffix : l.suffixes)
                    suffixes[suffix] = &l;
            }
        }
    };
    static const Index index;
    const QFileInfo info(path);
    if (const LanguageInfo *l = index.names.value(info.fileName()))
        return l;
    return index.suffixes.value(info.suffix().toLower(), &index.plain);
}

const QList<ServerInfo> &servers()
{
    static const QList<ServerInfo> list = {
        server("dart", "Dart and Flutter", {}, "Comes with the Flutter or Dart SDK"),
        server("typescript", "JavaScript and TypeScript",
               // TypeScript 7 has its own server. Older versions reject the option, and the next is tried.
               {"tsc --lsp --stdio", "typescript-language-server --stdio", "vtsls --stdio"},
               "npm install -g typescript"),
        server("python", "Python",
               {"basedpyright-langserver --stdio", "pyright-langserver --stdio", "pylsp", "jedi-language-server"},
               "npm install -g pyright"),
        server("rust", "Rust", {"rust-analyzer"}, "rustup component add rust-analyzer"),
        server("go", "Go", {"gopls"}, "go install golang.org/x/tools/gopls@latest"),
        server("clangd", "C and C++", {"clangd"}, "Install clangd (package clang-tools-extra or clangd)"),
        server("java", "Java", {"jdtls"}, "Install Eclipse JDT Language Server (jdtls)"),
        server("kotlin", "Kotlin", {"kotlin-lsp --stdio", "kotlin-language-server"}, "Install kotlin-lsp"),
        server("swift", "Swift", {"sourcekit-lsp"}, "Comes with the Swift toolchain"),
        server("csharp", "C#", {"csharp-ls"}, "dotnet tool install -g csharp-ls"),
        server("php", "PHP", {"intelephense --stdio", "phpactor language-server"}, "npm install -g intelephense"),
        server("ruby", "Ruby", {"ruby-lsp", "solargraph stdio"}, "gem install ruby-lsp"),
        server("bash", "Shell", {"bash-language-server start"}, "npm install -g bash-language-server"),
        server("lua", "Lua", {"lua-language-server"}, "Install lua-language-server"),
        server("zig", "Zig", {"zls"}, "Install zls"),
        server("svelte", "Svelte", {"svelteserver --stdio"}, "npm install -g svelte-language-server"),
        server("html", "HTML", {"vscode-html-language-server --stdio"}, "npm install -g vscode-langservers-extracted"),
        server("css", "CSS", {"vscode-css-language-server --stdio"}, "npm install -g vscode-langservers-extracted"),
        server("json", "JSON", {"vscode-json-language-server --stdio"}, "npm install -g vscode-langservers-extracted"),
        server("yaml", "YAML", {"yaml-language-server --stdio"}, "npm install -g yaml-language-server"),
        server("toml", "TOML", {"taplo lsp stdio"}, "Install taplo"),
    };
    return list;
}

QString configuredCommand(const QString &key)
{
    return Settings::config()[configKey()][key].toString();
}

void setConfiguredCommand(const QString &key, const QString &command)
{
    QJsonObject commands = Settings::config()[configKey()].toObject();
    if (command.trimmed().isEmpty())
        commands.remove(key);
    else
        commands[key] = command.trimmed();
    Settings::setConfigValue(configKey(), commands);
}

QList<QStringList> serverCommands(const QString &key)
{
    // Only the user's settings and PATH are consulted, never files in the project: these
    // programs start by themselves, and a downloaded project must not get to choose them.
    QList<QStringList> candidates;
    if (const QString own = configuredCommand(key); !own.isEmpty()) {
        candidates << QProcess::splitCommand(own);
    } else if (key == u"dart") {
        candidates << QStringList{key, QStringLiteral("language-server"), QStringLiteral("--protocol=lsp")};
    } else {
        for (const ServerInfo &s : servers())
            if (s.key == key)
                candidates = s.commands;
    }
    QList<QStringList> out;
    for (QStringList &command : candidates) {
        if (command.isEmpty())
            continue;
        command[0] = Tools::find(command[0]);
        if (!command[0].isEmpty())
            out << command;
    }
    return out;
}

} // namespace Languages
