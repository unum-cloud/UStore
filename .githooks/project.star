# UStore's own checks, behind the settings the shared checks read.

settings(
    shared_sha256 = "e9313aeb7767c7a0a2aa59158c09b40233966212be837ca761eb79980a15c3f7",
    project_name = "UStore",
    project_namespace = "unum::ustore",
    project_include_prefix = "ustore",
    sibling_projects = ["numkong", "stringzilla", "usearch", "forkunion", "smashtable", "ucall", "uform"],
    abbreviations_refused = ["hi", "lo", "bot", "acc", "accum", "tmp", "temp", "res", "bcast", "ext", "idx", "cnt", "buf", "len", "str", "val", "obj", "elem", "iter"],
    # Words a member access may repeat beyond the shared idioms, such as a symmetric link `rival->rival`.
    self_repeat_words_kept = [],
    # Words no library C or C++ name carries as a whole snake_case word; the Vocabulary table in CONTRIBUTING.md
    # names the word that replaces each.
    identifier_words_refused = [],
    # Hand-over words no name carries in any language, split at camelCase too: say who owns a thing and until when.
    ownership_words_refused = ["lent", "lend", "lends", "lending", "lender", "borrow", "borrowed", "borrows", "borrowing", "loan", "lease"],
    # Names no library record member carries, trailing underscore stripped: say what it holds and when.
    member_names_refused = [],
    # Names the word lists above let pass: spellings of the languages and libraries called, qualified as `fu::pool_t`
    # or ending in `*` for a prefix.
    identifier_words_exempt = ["borrow", "borrow_mut", "borrow_raw", "Borrow", "BorrowMut", "Borrowed", "BorrowedFd", "BorrowedHandle"],
    # Patterns that start the names of the third-party APIs the code calls: no vocabulary check judges such a name, nor
    # a member of a value declared with its type.
    third_party_identifier_prefixes = ["yyjson_", "spdk_", "Py"],
    rustfmt_command = "cargo +stable fmt",
    std_collections_baseline_paths = [],
    # Uppercase non-cache CMake names this project publishes, and the third-party and toolchain inputs it sets.
    cmake_published_variables = [],
    cmake_third_party_variables = ["FETCHCONTENT_QUIET", "YYJSON_INSTALL", "FMT_MODULE", "CPACK_ARCHIVE_COMPONENT_INSTALL", "CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY", "CPACK_COMPONENTS_ALL", "CPACK_GENERATOR", "CPACK_PACKAGE_NAME", "CPACK_STRIP_FILES", "EMSCRIPTEN_SYSTEM_PROCESSOR"],
    codegen_macro_prefix = "",
    # Its macro prefix, the headers that alone read the compiler's platform predefines, and the predefines beyond
    # the operating systems and compilers that its identity also answers.
    macro_prefix = "USTORE",
    identity_headers = ["c/ustore/types.h"],
    platform_predefines_refused = [],
    # The helpers that replace `std::min` and `std::max`, which spell no name `<windows.h>` takes as a macro.
    minmax_helpers = "fu::min_of or fu::max_of from types.hpp",
    # The C helper that steps an address forward by bytes, beside its `const_` twin.
    project_advance_bytes = "ustore_py_advance_bytes_",
    # The one header whose helpers may call the device bit intrinsics, empty where the project has no device code.
    device_bit_helpers_path = "",
    # The libraries this one builds on, as an alternation of their macro prefixes, whose `_ARCH_` flags and GPU
    # generation targets belong to their own builds.
    library_macro_prefixes = ["NUMKONG", "STRINGZILLA"],
    # What a rejected owning container or string gives way to here.
    owning_replacements = "st::vector or sz::string_t with their status verbs",
    # The short namespace alias a harness may declare, beside the full namespace and the include prefix.
    project_namespace_alias = "",
    # The test files that are harness and own stdout, as shell patterns.
    stdout_harness_paths = ["test/harness.hpp", "test/main.cpp"],
    # The directories whose C and C++ sources the three gates and the nesting limit judge.
    gated_source_directories = ["include", "src", "src_stub"],
    # Test and bench units waived to include a private header or source, each explained under CONTRIBUTING's
    # "Private Surface Waivers"; adding one is a decision for review, so it lands with the include it waives.
    private_surface_tests = ["test/abi/executors.cpp", "test/abi/fixture.hpp", "test/nvme/compaction.cu", "test/nvme/compaction_absent.cpp", "test/nvme/compaction_device.cpp", "test/nvme/tree.cpp", "test/vram/fake_amd_bundles.cpp", "test/vram/towers.cpp"],
    # The Python test files that are scaffolding, the only ones that may skip from inside a function.
    python_test_scaffolding_paths = ["test/conftest.py", "test/base.py"],
    # The GPU vendors whose `<PREFIX>_ARCH_<VENDOR>_` switches one unit may carry together, empty without GPU code.
    gpu_vendor_switches = ["CUDA", "ROCM", "METAL"],

    # The static objects kept on purpose, as an alternation of their types: the GPU driver tables loaded once per
    # process, and DPDK's per-process record, which SPDK allows only once per process.
    static_objects_kept = ["gpu_runtime_t", "linux_spdk_process_t"],
    # Whether the Shared Bindings checks, which only the engines with SDK bindings carry, judge this repository.
    shared_bindings = True,
    # The files a `Release: vX.Y.Z` commit must carry the version in, checked site by site by commit-msg.
    release_sites = [
        {"kind": "equals", "path": "VERSION", "text": "{version}"},
        {"kind": "stamped", "path": "Cargo.toml", "text": "version = \"{version}\"", "prefix": "version = \""},
        {"kind": "stamped", "path": "pixi.toml", "text": "version = \"{version}\"", "prefix": "version = \""},
        {"kind": "stamped", "path": "mojo/pixi.toml", "text": "version = \"{version}\"", "prefix": "version = \""},
        {"kind": "line", "path": "c/ustore/types.h", "text": "#define USTORE_VERSION_MAJOR {major}", "label": "c/ustore/types.h:MAJOR"},
        {"kind": "line", "path": "c/ustore/types.h", "text": "#define USTORE_VERSION_MINOR {minor}", "label": "c/ustore/types.h:MINOR"},
        {"kind": "line", "path": "c/ustore/types.h", "text": "#define USTORE_VERSION_PATCH {patch}", "label": "c/ustore/types.h:PATCH"},
    ],
    # Paths no check judges: the selftest carries one violation per check by design, and the vendored
    # `c/<lib>/arrow_abi.h` and `python/dlpack.h` are Arrow's and DLPack's own text, kept verbatim.
    judging_exempt = [".githooks/selftest", ".githooks/*.star", "c/*/arrow_abi.h", "python/dlpack.h"],
    # The shared checks UStore's own rules replace with a wider match.
    replaced_checks = ["boolean_parameters"],
)

# region UStore Rules

USTORE_C_SOURCES = ["*.c", "*.h", "*.hpp", "*.cpp", "*.cc", "*.cxx", "*.cu", "*.cuh"]
CPP_FAMILY = ["*.hpp", "*.cpp", "*.cc", "*.cxx", "*.cu", "*.cuh"]
COMMENT_OR_DOCBLOCK_LINE = r"^\s*(//|/\*|\*( |/|$))"

def _speaks_c_comments(path):
    """Whether the path is written in a language with C comments."""
    return any([path.endswith(extension) for extension in [".c", ".h", ".hpp", ".cpp", ".cc", ".cu", ".cuh", ".hip", ".metal", ".pml"]])

def _uncommented_block_spans(line, in_comment):
    """Drops what a block comment covers, as the awk scanners do: returns the line and whether a comment stays open."""
    if in_comment:
        closing = line.find("*/")
        if closing < 0:
            return [None, True]
        line = line[closing + 2:]
    return [line, False]

def _blank_line_runs(c):
    if not c.added():
        return []
    runs = []
    fence = False
    previous = 0
    for line in c.hit_lines(["fence", "blank"]):
        if c.has("fence", line):
            fence = not fence
        elif not fence:
            if previous == line - 1:
                runs.append("%d: consecutive blank lines" % line)
            previous = line
    if not runs:
        return []
    return [c.deny(runs, "%s separates paragraphs with more than one blank line - Markdown needs exactly one:" % c.path())]

check("blank_line_runs", _blank_line_runs, paths = ["*.md"], view = "raw", when = "always",
      patterns = {"fence": r"^(```|~~~)", "blank": r"^\s*$"})
example(rejects = "blank_line_runs", path = "docs/probe.md", text = "First paragraph.\n\n\nSecond paragraph.\n")
example(accepts = "blank_line_runs", path = "docs/probe.md", text = "First paragraph.\n\n```sh\necho one\n\n\necho two\n```\n")

check("markdown_docblocks", paths = USTORE_C_SOURCES, view = "raw",
      patterns = {"structure": r"^\s*\*\s+(#{1,4}\s|-\s+[^@\s]|[0-9]+\.\s)"},
      message = "{path} puts a Markdown heading or list inside a docblock - use Doxygen tags such as @note,\n" +
                "            @throws and @param, or plain sentences:")
example(rejects = "markdown_docblocks", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "/**\n *  @brief Probes one key.\n *\n *  ## Class Specs\n */\nint probe(int key);\n"))
example(accepts = "markdown_docblocks", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "/**\n *  @brief Probes one key.\n *\n *  @par Statuses:\n *  - @c success_k\n */\nint probe(int key);\n"))

def _docblock_indent(c):
    misindented = []
    inside = False
    for line in c.hit_lines(["open", "close", "glued", "single"]):
        if inside and c.has("close", line):
            if c.is_added(line) and c.has("single", line):
                misindented.append("line %d: one space past the asterisk" % line)
            inside = False
            continue
        if inside and c.is_added(line):
            if c.has("glued", line):
                misindented.append("line %d: text glued to the asterisk" % line)
            elif c.has("single", line):
                misindented.append("line %d: one space past the asterisk" % line)
        if c.has("open", line) and not c.has("close", line):
            inside = True
    if not misindented:
        return []
    return [c.deny(misindented, "%s indents docblock text one space past the asterisk - use two, as in ` *  @brief`:" % c.path())]

check("docblock_indent", _docblock_indent, paths = USTORE_C_SOURCES, view = "raw", unless = ["open", "close"], patterns = {
    "open": r"^\s*/\*\*",
    "close": r"\*/",
    "glued": r"^\s*\*[^\s/]",
    "single": r"^\s*\* [^\s]",
})
example(rejects = "docblock_indent", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "/**\n *  @brief Probes one key.\n *\n * Returns the slot it found.\n */\nint probe(int key);\n"))

check("ansi_escapes", paths = USTORE_C_SOURCES, view = "raw", patterns = {"escape": r"\\033\[|\\x1[bB]\[|\\e\[|\\u001[bB]\["},
      message = "{path} writes a raw ANSI escape - style output with `fmt::fg` or `fmt::styled`, empty when the stream is piped:")
example(rejects = "ansi_escapes", path = "tools/probe.cpp", text = source_file("tools/probe.cpp", "char const *probe_color = \"\\033[31m\";\n"))
example(accepts = "ansi_escapes", path = "tools/probe.cpp", text = source_file("tools/probe.cpp", "auto probe_color = fmt::fg(fmt::color::red);\n"))

check("qualified_namespace", paths = CPP_FAMILY, view = "raw", unless = ["comment", "namespace", "foreign", "member"], patterns = {
    "spelled": r"unum::ustore::",
    "comment": r"^\s*(\*|//|/\*)",
    "namespace": r"using namespace unum::ustore|namespace unum::ustore|namespace [a-z_]+ = unum::ustore(::[a-z_]+)*;",
    "foreign": r"struct (std|fmt)::[A-Za-z_]+<([^<>]*, *)?unum::ustore::|using type = typename unum::ustore::",
    "member": r"^    unum::ustore::utilities::[a-z_]+_t [a-z_]+;$",
}, message = "{path} spells unum::ustore:: in full - the name is already in scope through a `using` directive\n" +
             "            or the enclosing namespace; only a foreign template specialization or a global handle's member earns it:")
example(rejects = "qualified_namespace", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(unum::ustore::utilities::uuid128_t key) { return 0; }\n"))
example(accepts = "qualified_namespace", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "struct ustore_probe_handle_t {\n    unum::ustore::utilities::arena_memory_t memory;\n};\n"))
example(accepts = "qualified_namespace", path = "test/probe.cpp",
        text = source_file("test/probe.cpp", "namespace util = unum::ustore::utilities;\ninline int probe(util::uuid128_t key) { return 0; }\n"))

OPENED_NAMESPACE = r"(^|[^A-Za-z0-9_])namespace(\s+[A-Za-z_][A-Za-z0-9_:]*)?\s*\{"

def _top_level_namespaces(lines):
    """The namespaces a C++ source opens at file scope, as `[line, name]`, past comments, literals and directives."""
    opened = []
    continued = False
    state = ""
    depth = 0
    for number, line in enumerate(lines, 1):
        if continued:
            continued = line.endswith("\\")
            continue
        code = []
        position = 0
        for _ in range(len(line) + 1):
            if position >= len(line):
                break
            character = line[position]
            pair = line[position:position + 2]
            position += 1
            if state == "block":
                if pair == "*/":
                    state = ""
                    position += 1
                continue
            if state != "":
                if character == "\\":
                    position += 1
                elif character == state:
                    state = ""
                continue
            if pair == "//":
                break
            if pair == "/*":
                state = "block"
                position += 1
                continue
            if character == "\"" or character == "'":
                state = character
                continue
            code.append(character)
        code = "".join(code)
        if state != "block":
            state = ""
        if re.match(r"\s*#", code):
            continued = line.endswith("\\")
            continue
        if depth == 0:
            found = re.search(OPENED_NAMESPACE, code)
            if found:
                opened.append([number, _opened_namespace(found.group(0))])
        depth += code.count("{") - code.count("}")
    return opened

def _opened_namespace(text):
    """The name an `OPENED_NAMESPACE` match opens, `<anonymous>` for none."""
    name = re.sub(r"\s*\{$", "", re.sub(r"^.*namespace\s*", "", text, 1), 1)
    return "<anonymous>" if name == "" else name

def _head_entries(t):
    """Each directory at HEAD, `.` for the root, with the files and directories right under it."""
    entries = {}
    for path in t.files("head"):
        parts = path.split("/")
        for depth in range(len(parts)):
            directory = "/".join(parts[:depth]) if depth else "."
            if not directory in entries:
                entries[directory] = []
            if not parts[depth] in entries[directory]:
                entries[directory].append(parts[depth])
    return entries

fact("head_entries", _head_entries)

def _namespace_directories(c):
    if not c.added():
        return []
    path = c.path()
    directory = path.rpartition("/")[0] if "/" in path else "."
    allowed = " unum ustore ashvardanian numkong stringzilla forkunion smashtable "
    for name in re.sub(r"^c(pp)?/", "", directory, 1).replace("/", "\n").split():
        allowed += name + " " + name.rpartition("_")[2] + " "
    for child in c.fact("head_entries").get(directory, []):
        allowed += child + " "
    misplaced = []
    for hit in c.hits("namespace", scope = "file"):
        number = hit.line
        opened = re.sub(r"\s*\{.*", "", re.sub(r"^\s*namespace\s*", "", hit.text, 1), 1)
        if opened == "":
            misplaced.append("line %d: a nameless namespace" % number)
            continue
        for name in opened.split(":"):
            if name != "" and not (" " + name + " ") in allowed:
                misplaced.append("line %d: namespace %s" % (number, name))
    if not misplaced:
        return []
    return [c.deny(misplaced, "%s opens a namespace no directory backs - use the directory's namespace, and `static` for file-local helpers:" % c.path())]

NAMESPACE_EXEMPT = ["src/nvme/*", "test/nvme_*", "bench/nvme_*", "tools/nvme_*"]

check("namespace_directories", _namespace_directories, paths = USTORE_C_SOURCES, exclude = NAMESPACE_EXEMPT, view = "raw",
      when = "always", patterns = {"namespace": r"^\s*namespace(\s+[A-Za-z_][A-Za-z0-9_:]*)?\s*\{"})
example(rejects = "namespace_directories", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "namespace stub {\ninline int probe() { return 0; }\n} // namespace stub\n"))
example(accepts = "namespace_directories", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "namespace unum::ustore {\ninline int probe() { return 0; }\n} // namespace unum::ustore\n"))
example(accepts = "namespace_directories", path = "include/ustore/probe.hpp",
        head = {"include/ustore/extlib": gitlink("1111111111111111111111111111111111111111")},
        text = source_file("include/ustore/probe.hpp", "namespace extlib {\ninline int probe() { return 0; }\n} // namespace extlib\n"),
        files = {"include/ustore/extlib": gitlink("1111111111111111111111111111111111111111")})

def _namespace_reopened(c):
    if not c.added():
        return []
    # A name the comment-blanked lines open only once, the lexer below can never see reopened.
    names = [_opened_namespace(hit.text[hit.start:hit.end]) for hit in c.hits("namespace", scope = "file")]
    if not [name for index, name in enumerate(names) if name in names[:index]]:
        return []
    lines = c.lines()
    namespaces = _top_level_namespaces(lines)
    opened = {}
    reopening = []
    for number, name in namespaces:
        if name in opened:
            reopening.append([number, name])
        opened[name] = True
    reopened = []
    last = ""
    for number, name in reopening:
        foreign = False
        gap = number - 1
        for _ in range(number):
            if gap <= 0 or lines[gap - 1] == "} // namespace " + name:
                break
            if re.match(r"struct (fmt|std)::[a-z_]+<", lines[gap - 1]):
                foreign = True
            gap -= 1
        if not foreign:
            reopened.append("%s:%d: reopens namespace %s" % (c.path(), number, name))
            last = name
    if not reopened:
        return []
    return [c.deny(reopened, "%s reopens namespace %s - keep includes in the preamble and open each namespace once:" % (c.path(), last))]

check("namespace_reopened", _namespace_reopened, paths = USTORE_C_SOURCES, exclude = NAMESPACE_EXEMPT, view = "code",
      when = "always", patterns = {"namespace": OPENED_NAMESPACE})
example(rejects = "namespace_reopened", path = "test/probe.hpp", text = source_file("test/probe.hpp", """namespace unum::ustore::test {
int first;
} // namespace unum::ustore::test

namespace unum::ustore::test {
int second;
} // namespace unum::ustore::test
"""))
example(accepts = "namespace_reopened", path = "test/probe.hpp",
        text = source_file("test/probe.hpp", "namespace unum::ustore::test {\nint first;\nint second;\n} // namespace unum::ustore::test\n"))

check("trailing_returns", paths = USTORE_C_SOURCES, view = "raw", unless = ["lambda"], patterns = {
    "trailing": r"^\s*((static|inline|constexpr|friend)\s+)*auto\s+[A-Za-z_].*->\s|^\s*->\s",
    "lambda": r"\[[^\]]*\]\s*\(|requires|concept",
}, message = "{path} declares a trailing return type - write `status_t insert(key_t key)`,\n" +
             "            not `auto insert(key_t key) -> status_t`:")
example(rejects = "trailing_returns", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "auto probe(int key) -> int;\n"))
example(accepts = "trailing_returns", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "int probe(int key);\ninline int twice(int key) { return [](int value) -> int { return value * 2; }(key); }\n"))

check("redundant_nodiscard", paths = CPP_FAMILY, view = "raw", unless = ["record"], patterns = {
    "nodiscard": r"\[\[nodiscard\]\]\s+((static|inline|constexpr|virtual)\s+)*(status_t|expected<)",
    "record": r"struct|enum",
}, message = "{path} repeats [[nodiscard]] on a status_t/expected signature - both types are\n" +
             "            marked [[nodiscard]] themselves, so drop the annotation:")
example(rejects = "redundant_nodiscard", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "[[nodiscard]] status_t probe();\n"))
example(accepts = "redundant_nodiscard", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "[[nodiscard]] int probe();\n"))

def _expected_bindings(c):
    bound = [line for line in c.hit_lines(["participle", "suffixed"]) if c.is_added(line) and not c.has("comment", line) and
             (c.has("suffixed", line) or not (c.has("parsing", line) or c.has("status", line)))]
    if not bound:
        return []
    return [c.deny(bound, "%s binds an expected as [payload, participle] - the status half is `status` or `<verb>_status`:" % c.path())]

check("expected_bindings", _expected_bindings, paths = CPP_FAMILY, view = "raw", unless = ["comment", "parsing", "status"], patterns = {
    "participle": r"auto( const)?&? \[[a-z_]+, [a-z_]+\] =",
    "suffixed": r"auto( const)?&? \[[a-z_]+_status, ",
    "comment": COMMENT_OR_DOCBLOCK_LINE,
    "parsing": r"\b(from_chars|to_chars|format_to_n)\(",
    "status": r"auto( const)?&? \[[a-z_]+, (status|[a-z]+(_[a-z]+)*_status)\] =",
})
example(rejects = "expected_bindings", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void probe() { auto [value, inserted] = insert(); }\n"))
example(accepts = "expected_bindings", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void probe() { auto [value, insert_status] = insert(); }\n"))

def _without_raw_strings(text):
    """Collapses each `R"delimiter(...)delimiter"` to `""`, the longest body first, as the sed backreference does."""
    output = []
    position = 0
    for _ in range(len(text) + 1):
        start = text.find("R\"", position)
        if start < 0:
            break
        rest = text[start + 2:]
        opener = re.match(r"[A-Za-z_]*\(", rest)
        closing = -1
        if opener:
            closing = rest.rfind(")" + opener.group(0)[:-1] + "\"")
        if opener and closing >= opener.end():
            output.append(text[position:start] + "\"\"")
            position = start + 2 + closing + len(opener.group(0)) + 1
        else:
            output.append(text[position:start + 1])
            position = start + 1
    output.append(text[position:])
    return "".join(output)

def _suffixed_template_names(c):
    suffixed = []
    for hit in c.hits("suffix"):
        if suffixed and suffixed[-1] == hit.line or c.has("comment", hit.line):
            continue
        line = re.sub(r"\"[^\"]*\"", "\"\"", _without_raw_strings(hit.text))
        probe = re.sub(r"(^|[^A-Za-z0-9_])(return|co_return|throw|case|else|new|delete)\s+", " (", line)
        if (re.search(r"(^|[^A-Za-z0-9_])(class|struct|union|using)\s+[A-Za-z_][A-Za-z0-9_]*_(gt|at)([^A-Za-z0-9_]|$)", probe) or
            re.search(r"[A-Za-z0-9_>*&]\s+[A-Za-z_][A-Za-z0-9_]*_at([^A-Za-z0-9_]|$)", probe)):
            suffixed.append(hit.line)
    if not suffixed:
        return []
    return [c.deny(suffixed, "%s names a symbol with a _gt or _at suffix - write `template <typename store_> class blobs_ref`:" % c.path())]

check("suffixed_template_names", _suffixed_template_names, paths = CPP_FAMILY, view = "raw", unless = ["comment"],
      patterns = {"suffix": r"_(gt|at)", "comment": r"^\s*(\*|//|/\*)"})
example(rejects = "suffixed_template_names", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "template <typename value_type_>\nstruct humanized_gt {};\n"))
example(accepts = "suffixed_template_names", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "template <typename value_type_>\nstruct humanized {};\n"))

def _private_member_underscores(c):
    if not c.hits("private", scope = "file"):
        return []
    members = []
    in_comment = False
    depth = 0
    kind = {}
    access = {}
    statement = ""
    for number, original in enumerate(c.lines(), 1):
        line, in_comment = _uncommented_block_spans(original, in_comment)
        if line == None:
            continue
        line = re.sub(r"/\*([^*]|\*[^/])*\*/", " ", line)
        opening = line.find("/*")
        if opening >= 0:
            line = line[:opening]
            in_comment = True
        line = re.sub(r"//.*", "", line, 1)
        record = kind.get(depth, "").startswith("record")
        if record and re.match(r"\s*(public|protected|private)\s*:", line):
            access[depth] = re.search(r"(public|protected|private)", line).group(0)
        elif (record and access.get(depth, "") != "public" and c.is_added(number) and
              re.match(r"\s*[A-Za-z_][A-Za-z0-9_:<>,*& ]*[\s*&]+[A-Za-z_][A-Za-z0-9_]*\s*(\[[^\]]*\])?\s*(=[^;]*|\{[^}]*\})?;\s*$", line) and
              not re.match(r"\s*(using|typedef|friend|return|static\s+constexpr|enum|class|struct)\s", line) and
              not "(" in line):
            name = re.sub(r"\s*(\[[^\]]*\])?\s*(=[^;]*|\{[^}]*\})?;\s*$", "", line, 1)
            name = re.sub(r".*[\s*&]", "", name, 1)
            if not name.endswith("_") and not name.endswith("_k"):
                members.append("line %d: %s" % (number, original))
        statement = statement + " " + line
        for index in range(len(line)):
            character = line[index]
            if character == "{":
                depth += 1
                if kind.get(depth - 1, "") == "code":
                    kind[depth] = "code"
                elif re.search(r"(^|[^A-Za-z0-9_])class([^A-Za-z0-9_]|$)", statement):
                    kind[depth] = "record"
                    access[depth] = "private"
                elif re.search(r"(^|[^A-Za-z0-9_])(struct|union)([^A-Za-z0-9_]|$)", statement):
                    kind[depth] = "record"
                    access[depth] = "public"
                elif re.search(r"(^|[^A-Za-z0-9_])(namespace|extern)([^A-Za-z0-9_]|$)", statement):
                    kind[depth] = "namespace"
                else:
                    kind[depth] = "code"
                statement = ""
            elif character == "}":
                if depth > 0:
                    kind.pop(depth, None)
                    access.pop(depth, None)
                    depth -= 1
                statement = ""
            elif character == ";":
                statement = ""
    if not members:
        return []
    return [c.deny(members, "%s declares a private or protected data member without a trailing underscore - write `size_`:" % c.path())]

# A finding is an added declaration, so it holds `;`, inside a class or past a private or protected label.
check("private_member_underscores", _private_member_underscores, paths = CPP_FAMILY, view = "raw",
      patterns = {"declaration": ";", "private": r"(^|[^A-Za-z0-9_])(class|private|protected)([^A-Za-z0-9_]|$)"})
example(rejects = "private_member_underscores", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "class probe_t {\n    int count;\n};\n"))
example(accepts = "private_member_underscores", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "class probe_t {\n    int count_;\n};\nstruct probe_view_t {\n    int count;\n};\n"))

CEIL_DIVISOR = r"([A-Za-z0-9_]+(?:(?:\.|->|::)[A-Za-z0-9_]+)*(?:\([^();]*\)|\[[^\[\];]+\])?)"
CEIL_NUMERATOR = r"\((?:[^();,]|\([^();]*\))+\+\s*"
HAND_CEIL = CEIL_NUMERATOR + CEIL_DIVISOR + r"\s*-\s*1[uUlL]*\s*\)\s*/\s*" + CEIL_DIVISOR
LITERAL_CEIL = CEIL_NUMERATOR + r"([1-9][0-9]*)[uUlL]*\s*\)\s*/\s*([0-9]+)[uUlL]*"

def _hand_ceils(c):
    unquoted = c.lines(view = "prose")
    def stands_alone(hit):
        # A name before the parenthesis makes it a call, and what follows the divisor makes it another one
        called = hit.start > 0 and re.match(r"[A-Za-z0-9_]", hit.text[hit.start - 1])
        continued = re.match(r"[A-Za-z0-9_.(\[']|->|::", hit.text[hit.end:])
        return not called and not continued and unquoted[hit.line - 1][hit.start] == "("
    # Text inside a string literal only talks about a rounding
    roundings = [hit for hit in c.hits("mask") if unquoted[hit.line - 1][hit.start] == "&"]
    for hit in c.hits("ceil"):
        match = re.match(HAND_CEIL, hit.text[hit.start:hit.end])
        # The suffix of a number changes no value, while names differ in every letter
        addend, divisor = [re.sub(r"^([0-9]+)[uUlL]+$", r"\1", match.group(side)) for side in (1, 2)]
        if addend == divisor and stands_alone(hit):
            roundings.append(hit)
    for hit in c.hits("literal"):
        match = re.match(LITERAL_CEIL, hit.text[hit.start:hit.end])
        if int(match.group(1)) + 1 == int(match.group(2)) and stands_alone(hit):
            roundings.append(hit)
    if not roundings:
        return []
    return [c.deny(roundings, ("%s hand-rolls rounding - write divide_round_up, round_up_to_multiple or round_down_to_multiple\n" +
                               "            from ustore/utilities/types.hpp:") % c.path())]

# The stand-in library includes no engine header, so it has no helper to call
check("hand_ceils", _hand_ceils, paths = CPP_FAMILY, exclude = ["src_stub/*"],
      patterns = {"ceil": HAND_CEIL, "literal": LITERAL_CEIL, "mask": r"&\s*~\s*\([^()]+-\s*1\s*\)"})
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int count) { return (count + 16 - 1) / 16; }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe() { return (sizeof(key_t) + sizeof(word_t) - 1) / sizeof(word_t); }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int n) { return divide_round_up(n, 8) + (n + 16 - 1u) / 16; }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int count) { return (count + 15) & ~(16 - 1); }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int count) { return (count + 7) / 8; }\n"))
example(accepts = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int count) { return divide_round_up(count, 16); }\n"))
example(accepts = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int offset, int length, int columns) { return (offset + length - 1) / columns; }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(box_t const* box, int n) { return (n + box->width - 1) / box->width; }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline unsigned probe(unsigned n) { return (n + 16 - 1) / 16u; }\n"))
example(rejects = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline unsigned probe(unsigned n) { return (n + 16u - 1) / 16; }\n"))
example(accepts = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int count) { return (count + 7) / 8'192; }\n"))
example(accepts = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int limit, int first, int width) { return min_of<int>(limit, first + width - 1) / width; }\n"))
example(accepts = "hand_ceils", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline char const* probe() { return \"round down with & ~(16 - 1)\"; }\n"))

check("printf", paths = CPP_FAMILY, view = "raw", patterns = {"print": r"\b(std::)?(f|s)?printf\s*\(|\bputs\s*\("},
      message = "{path} prints through the C stdio family - write fmt::println(\"{} rows\", count):")
example(rejects = "printf", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "inline void probe() { printf(\"probe\\n\"); }\n"))
example(accepts = "printf", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "inline void probe() { fmt::println(\"probe\"); }\n"))

check("partial_prints", paths = CPP_FAMILY, view = "raw", unless = ["newline", "redraw"],
      patterns = {"print": r"fmt::print\(", "newline": r"\\n\"", "redraw": r"fmt::print\(\"\\r"},
      message = "{path} prints half a line - fold it into one fmt::println, with fmt::styled or fmt::join:")
example(rejects = "partial_prints", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void probe() { fmt::print(\"probe\"); }\n"))
example(accepts = "partial_prints", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void probe() { fmt::print(\"probe\\n\"); fmt::print(\"\\rprobe\"); }\n"))

check("stl_streams", paths = CPP_FAMILY, view = "raw",
      patterns = {"stream": r"std::[a-z_]*stream|std::(cout|cerr|cin|clog|endl)\b|#\s*include\s*<(iostream|sstream|fstream|ostream|istream|iomanip)>"},
      message = "{path} uses C++ iostreams - print through fmt::, read files through C stdio or mmap:")
example(rejects = "stl_streams", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "#include <iostream>\n"))
example(accepts = "stl_streams", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp", "#include <fmt/core.h>\n"))

def _rebuilds_range(line):
    """Whether the line rebuilds a range from the `.data()` and `.size()` of one spelled expression."""
    for separator_start in range(len(line)):
        separator = "." if line[separator_start] == "." else ("->" if line[separator_start:separator_start + 2] == "->" else "")
        if separator == "" or not line[separator_start + len(separator):].startswith("data()"):
            continue
        after = line[separator_start + len(separator) + 6:]
        comma = re.match(r", *", after)
        if not comma:
            continue
        after = after[comma.end():]
        for start in range(separator_start):
            spelled = line[start:separator_start]
            if not after.startswith(spelled) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.()>-]*", spelled):
                continue
            if not re.match(r"(\.|->)size\(\) *[})]", after[len(spelled):]):
                continue
            if re.search(r"(\{|(span|string_view|_view_t|_span_t)(<.*>)?( const)?( [a-z_]+)? *\() *$", line[:start]):
                return True
    return False

def _range_reconstruction(c):
    rebuilt = [hit.line for hit in c.hits("data") if c.has("size", hit.line) and _rebuilds_range(hit.text)]
    if not rebuilt:
        return []
    return [c.deny(rebuilt, "\n".join([
        "%s rebuilds a range from its own .data()/.size() - pass the range itself," % c.path(),
        "            or add the missing accessor or conversion:",
    ]))]

check("range_reconstruction", _range_reconstruction, paths = CPP_FAMILY, view = "raw", unless = ["size"],
      patterns = {"data": r"data\(\)", "size": r"size\(\)"})
example(rejects = "range_reconstruction", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline void probe(span_t values) { consume(std::span<int const>(values.data(), values.size())); }\n"))
example(accepts = "range_reconstruction", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void probe(span_t values) { consume(values); }\n"))

check("data_null_probe", paths = CPP_FAMILY, view = "raw", patterns = {"probe": r"![A-Za-z_][A-Za-z0-9_.]*\.data\(\)|\.data\(\) *== *nullptr"},
      message = "{path} probes emptiness through .data() - write `if (values.empty())`:")
example(rejects = "data_null_probe", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline bool probe(span_t values) { return !values.data(); }\n"))
example(accepts = "data_null_probe", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline bool probe(span_t values) { return values.empty(); }\n"))

check("call_chained_subscript", paths = CPP_FAMILY, view = "raw", patterns = {"chained": r"[A-Za-z0-9_>]\([^()]*\)\["},
      message = "{path} subscripts a call result - write matrix(row, column) or results[index],\n" +
                "            never results.data()[index]:")
example(rejects = "call_chained_subscript", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(matrix_t matrix) { return matrix.entry(0)[1]; }\n"))
example(accepts = "call_chained_subscript", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(matrix_t matrix, int *owner) { return matrix(0, 1) + (*owner)[1]; }\n"))

check("binding_call_subscript", paths = BINDING_SOURCES + ["*.md"], exclude = ["test/*", "*test.*", "*_test.go", "python/*.c"], view = "raw",
      patterns = {"chained": r"[A-Za-z0-9_>\]]\(([^()]|\([^()]*\))*\)(\?|\.unwrap\(\))?\[($|[^\]^u]|u[^n])"},
      message = "{path} subscripts a call result; add an accessor taking the position, like values.length(index),\n" +
                "            or name the result first:")
example(rejects = "binding_call_subscript", path = "mojo/ustore/probe.mojo",
        text = source_file("mojo/ustore/probe.mojo", "    var length = values.lengths()[1]\n"))
example(rejects = "binding_call_subscript", path = "python/ustore/probe.py",
        text = source_file("python/ustore/probe.py", "found = max((1, 2), (0, 3))[0]\n"))
example(accepts = "binding_call_subscript", path = "mojo/ustore/probe.mojo",
        text = source_file("mojo/ustore/probe.mojo", "    var length = values.length(1)\n    return outcome.unsafe_bitcast[Int]()[]\n"))
example(accepts = "binding_call_subscript", path = "README.md",
        text = source_file("README.md", "[Values](python/README.md)[^1] unpack as `keys, scores = found`.\n"))

check("call_value_unwrap", paths = CPP_FAMILY, view = "code", patterns = {"value": r"\)\.value\b([^(]|$)"},
      message = "{path} unwraps a call result with .value; bind it as auto [value, status] = call(...),\n" +
                "            and check the status:")
example(rejects = "call_value_unwrap", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(text_t text) { return parse(text).value; }\n"))
example(accepts = "call_value_unwrap", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int probe(text_t text) { auto [value, status] = parse(text); static_assert(std::is_same_v<int, int> && std::is_integral<int>::value, \"The parsed value stays an int, so callers read it as one\"); return value; }\n"))

check("expected_local_binding", paths = CPP_FAMILY, view = "code",
      patterns = {"local": r"^\s*([A-Za-z_]+::)?expected<[^()]*>(\s+const)?\s+[A-Za-z_][A-Za-z0-9_]*\s*(=|\{)\s*[A-Za-z_]"},
      message = "{path} declares an expected<…> local; bind it as auto [value, status] = call(...):")
example(rejects = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    util::expected<matrix_t> made = matrix_t::make(2, 3);\n"))
example(rejects = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    expected<refine_report_t> const healed = heal_(shard_plans_);\n"))
example(rejects = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    sz::expected<text_t> joined {text_t::make(\"a\")};\n"))
example(accepts = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    auto [matrix, status] = matrix_t::make(2, 3);\n"))
example(accepts = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "expected<index_t> make(config_t const &config) noexcept;\n"))
example(accepts = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    expected<cursor_t> cursor_init(std::span<key_t const> starts = {}) const noexcept;\n"))
example(accepts = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    expected<index_t> built {};\n    expected<index_t> assigned = {};\n"))
example(accepts = "expected_local_binding", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "    expected<response_t> response {{}, status_t {status_code_t::would_block_k}};\n"))

check("iterator_laundering", paths = USTORE_C_SOURCES, view = "raw", patterns = {"laundered": r"&\*[A-Za-z_]"},
      message = "{path} launders an iterator through &* - write `values.data() + offset`, or address the element:")
example(rejects = "iterator_laundering", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int *probe(iterator_t first) { return &*first; }\n"))
example(accepts = "iterator_laundering", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int *probe(span_t values, int offset) { return values.data() + offset; }\n"))

IN_HOUSE_ENGINES = ["src/ram/*", "src/nvme/*"]

check("in_house_never_throws", paths = IN_HOUSE_ENGINES, view = "raw", unless = ["comment"],
      patterns = {"throw": r"\bthrow\b|noexcept\s*\(\s*false\s*\)", "comment": COMMENT_OR_DOCBLOCK_LINE},
      message = "{path} throws in an in-house engine - answer a status_t, since every call of the engine table is noexcept:")
example(rejects = "in_house_never_throws", path = "src/ram/probe.cpp", text = source_file("src/ram/probe.cpp", "void probe() noexcept { throw 1; }\n"))
example(accepts = "in_house_never_throws", path = "src/ram/probe.cpp",
        text = source_file("src/ram/probe.cpp", "status_t probe() noexcept { return status_t::success_k; }\n"))

def _in_house_noexcept(c):
    missing = []
    head = ""
    first = 0
    touched = False
    for number, original in enumerate(c.lines(), 1):
        line = re.sub(r"\s*//.*$", "", original, 1)
        if re.match(r"\s*(/\*|\*|#|$)", line) or re.match(r"\s*((public|private|protected|default)\s*:|case )", line):
            head = ""
            first = 0
            touched = False
            continue
        if not first:
            first = number
        if c.is_added(number):
            touched = True
        opened = line
        if re.search(r"\) ?(const )?\{.*\}\s*;?\s*$", opened):
            opened = re.sub(r"\{.*$", "{", opened, 1)
        head = head + " " + opened
        if not re.search(r"\{\s*$", opened):
            if re.search(r"[;}]\s*$", line):
                head = ""
                first = 0
                touched = False
            continue
        text = re.sub(r"^ ", "", re.sub(r"\s+", " ", head), 1)
        defines = re.search(r"\)( const)?( ->[^{]*)? \{$", text) or re.search(r"\) : [^{]*\{$", text)
        control = re.search(r"^(if|else|for|while|switch|catch|do|return|\})", text) or re.search(r"(^| )(if|for|while|switch) \(", text)
        skipped = re.search(r"\[[^\]]*\] ?\(|= ?\[|(^| )(struct|class|union|enum|namespace|extern|concept|requires) |(^| )ustore_[a-z_]+\(", text)
        if touched and defines and not control and not skipped and not "noexcept" in text:
            missing.append("%d: %s" % (first, text))
        head = ""
        first = 0
        touched = False
    if not missing:
        return []
    return [c.deny(missing, "%s defines a function without noexcept in an in-house engine, which never throws:" % c.path())]

# Only an added line that is neither blank, a comment nor a directive joins a definition's head.
check("in_house_noexcept", _in_house_noexcept, paths = IN_HOUSE_ENGINES, view = "raw", patterns = {"code": r"^\s*([^\s#*/]|/([^/*]|$))"})
example(rejects = "in_house_noexcept", path = "src/ram/probe.cpp",
        text = source_file("src/ram/probe.cpp", "status_t probe(int value) { return value ? status_t::success_k : status_t::failure_k; }\n"))

check("cpython_format_shortcuts", paths = ["python/*.c"], view = "raw", unless = ["comment"], patterns = {
    "shortcut": r"\b(Py_BuildValue|PyArg_Parse[A-Za-z]*|PyArg_UnpackTuple)\s*\(",
    "comment": COMMENT_OR_DOCBLOCK_LINE,
}, message = "{path} calls a format-string shortcut of the C API - walk the arguments by hand and build results with\n" +
             "            PyDict_New and PyLong_FromUnsignedLongLong:")
example(rejects = "cpython_format_shortcuts", path = "python/probe.c", text = source_file("python/probe.c",
        "static int probe(PyObject *arguments, int *value) { return PyArg_ParseTuple(arguments, \"i\", value); }\n"))
example(accepts = "cpython_format_shortcuts", path = "python/probe.c", text = source_file("python/probe.c",
        "static PyObject *probe(PyObject *const *arguments, Py_ssize_t count) { return PyLong_FromSize_t(count); }\n"))

check("host_threads", paths = ["*.cu", "*.cuh"], view = "raw", patterns = {"thread": r"\bstd::(thread|jthread|async)\b|#include\s*<thread>|\bpthread_"},
      message = "{path} spawns host threads in a GPU backend - orchestrate devices with per-device\n" +
                "            non-blocking cudaStream_t + cudaEvent_t from one host thread:")
example(rejects = "host_threads", path = "src/probe.cuh", text = source_file("src/probe.cuh", "inline void probe() { std::thread worker; }\n"))
example(accepts = "host_threads", path = "src/probe.cuh",
        text = source_file("src/probe.cuh", "inline void probe(cudaStream_t stream, cudaEvent_t event) { cudaStreamWaitEvent(stream, event); }\n"))

check("gcc_atomics", paths = CPP_FAMILY, view = "raw", patterns = {"builtin": r"__atomic_[a-z_]+|__builtin_[a-z_]+|__ATOMIC_[A-Z_]+"},
      message = "{path} uses a GCC atomic builtin - write std::atomic_ref{word}.load(std::memory_order_acquire),\n" +
                "            naming the memory order at every access:")
example(rejects = "gcc_atomics", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int *word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }\n"))
example(accepts = "gcc_atomics", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int probe(int *word) { return atomic_ref_t {*word}.load(std::memory_order_acquire); }\n"))

def _annotate_release_before_unlock(c):
    probed = [hit.text[hit.start:hit.end].rpartition("(")[2] for hit in c.hits("acquire", scope = "file")]
    if not probed:
        return []
    texts = {hit.line: hit.text for hit in c.hits(["started", "release"], scope = "file")}
    misplaced = []
    inside = False
    for number in c.hit_lines(["started", "finished", "release"]):
        if c.has("started", number):
            word = re.search(r"&[a-z_]+", texts[number]).group(0)
            inside = True
            previous = number - 1
            for _ in range(number):
                if previous < 1 or not c.has("skipped", previous):
                    break
                previous -= 1
            if word in probed and not ("annotate_release(" + word + ")") in texts.get(previous, ""):
                misplaced.append("%s:%d: %s" % (c.path(), number, texts[number]))
        if c.has("finished", number):
            inside = False
        if inside and c.has("release", number):
            misplaced.append("%s:%d: %s" % (c.path(), number, texts[number]))
    if not misplaced:
        return []
    return [c.deny(misplaced, "\n".join([
        "%s misplaces the release of a probed word - write annotate_release(&word) immediately" % c.path(),
        "            before annotate_unlock_started(&word), never inside the bracket:",
    ]))]

# The line before an unlock bracket is the last one holding more than spaces that is not a `//` comment.
check("annotate_release_before_unlock", _annotate_release_before_unlock, paths = CPP_FAMILY, view = "raw",
      unless = ["acquire", "started", "finished", "release", "skipped"], patterns = {
    "annotate": "annotate_",
    "acquire": r"annotate_acquire\(&[a-z_]*",
    "started": r"annotate_unlock(_shared)?_started\(&[a-z_]+\)",
    "finished": r"annotate_unlock(_shared)?_finished\(",
    "release": r"annotate_release\(",
    "skipped": r"^([ \t]*|\s*//.*)$",
})
example(rejects = "annotate_release_before_unlock", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline void probe(int *word) {\n    annotate_acquire(&word);\n    annotate_unlock_started(&word);\n    annotate_unlock_finished(&word);\n}\n"))
example(accepts = "annotate_release_before_unlock", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline void probe(int *word) {\n    annotate_acquire(&word);\n    annotate_release(&word);\n    annotate_unlock_started(&word);\n    annotate_unlock_finished(&word);\n}\n"))

# `::` is part of a qualified name, so the colon that opens a base list stands alone.
check("inheritance", paths = within(["include", "src"], [".h", ".cpp", ".hpp", ".cu", ".cuh", ".hip", ".cc", ".cxx"]), view = "raw",
      unless = ["comment", "kept"], patterns = {
    "derived": r"^\s*(template\s*<.*>\s*)?(struct|class)\s+[A-Za-z_]([A-Za-z0-9_<>, ]|::)*\s*(final\s*)?:\s*(public|protected|private|[A-Za-z_])",
    "comment": COMMENT_OR_DOCBLOCK_LINE,
    "kept": r"formatter<|std::(true|false)_type|std::integral_constant|std::bool_constant|enum\s+(struct|class)",
}, message = "{path} derives a type - hold the shared part as a member, or share a free function:")
example(rejects = "inheritance", path = "src/probe.hpp", text = source_file("src/probe.hpp", "struct probe_t : base_t {};\n"))
example(accepts = "inheritance", path = "src/probe.hpp", text = source_file("src/probe.hpp",
        "struct probe_t {\n    base_t base;\n};\ntemplate <>\nstruct fmt::formatter<probe_t> : fmt::formatter<int> {};\n"))

check("verification_cites_symbols", paths = ["verification/*"], view = "raw", patterns = {"pinned": r"[A-Za-z0-9_]\.[A-Za-z]+:[0-9]"},
      message = "{path} pins a citation to a line number, which drifts with every edit above it - cite the symbol\n" +
                "            and its file instead, as `poll` in `linux_uring_files_disk.hpp`:")
example(rejects = "verification_cites_symbols", path = "verification/probe.md", text = "The wait follows `linux_uring_files_disk.hpp:120`.\n")
example(accepts = "verification_cites_symbols", path = "verification/probe.md", text = "The wait follows `poll` in `linux_uring_files_disk.hpp`.\n")

check("python_version_probe", paths = ["*.py", "*.pyi"], view = "raw", patterns = {"version": r"sys\.version[^_]"},
      message = "{path} parses `sys.version`, a human-readable string - use `sys.version_info` for\n" +
                "            comparisons or `platform.python_version()` for display:")
example(rejects = "python_version_probe", path = "python/probe.py", text = source_file("python/probe.py",
        "import sys\n\nBANNER = \"Python \" + sys.version + \".\"\n\"\"\"The banner the tool prints.\"\"\"\n"))
example(accepts = "python_version_probe", path = "python/probe.py", text = source_file("python/probe.py",
        "import sys\n\nMODERN = sys.version_info >= (3, 10)\n\"\"\"Whether the interpreter is recent.\"\"\"\n"))

# The quotient sits before any `//` or `#` comment on its line.
check("quotient_compared_to_zero", view = "raw",
      paths = ["*.c", "*.h", "*.hpp", "*.cpp", "*.cu", "*.cuh", "*.rs", "*.zig", "*.go", "*.cs", "*.java", "*.swift", "*.ts", "*.js", "*.mojo", "*.py"],
      patterns = {"quotient": r"^([^/#\n]|/[^/#\n])*/\s*[A-Za-z_][A-Za-z0-9_.()]*\s*[=!]=+\s*0([^.0-9]|$)"},
      message = "{path} compares an integer quotient against zero; write `numerator < denominator`:")
example(rejects = "quotient_compared_to_zero", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline bool probe(int numerator, int denominator) { return numerator / denominator == 0; }\n"))
example(accepts = "quotient_compared_to_zero", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline bool probe(int numerator, int denominator) { return numerator < denominator; }\n"))

def _code_before_comments(line):
    """Cuts a line at its first `//` or `/*`: returns the code and whether a block comment stays open."""
    slash = line.find("//")
    block = line.find("/*")
    if slash >= 0 and (block < 0 or slash < block):
        return [line[:slash], False]
    if block >= 0:
        return [line[:block], True]
    return [line, False]

def _include_symbols(c):
    lines = c.lines()
    used = {}
    listed = {}
    in_comment = False
    for number, original in enumerate(lines, 1):
        line, in_comment = _uncommented_block_spans(original, in_comment)
        if line == None:
            continue
        if re.match(r"\s*#\s*include", line):
            found = re.search(r"//.*`", line)
            if c.is_added(number) and found:
                listed[number] = line[found.start():]
            continue
        line = re.sub(r"\"([^\"\\]|\\.)*\"", "\"\"", line)
        line = re.sub(r"/\*([^*]|\*[^/])*\*/", " ", line)
        line, in_comment = _code_before_comments(line)
        for name in re.findall(r"[A-Za-z_][A-Za-z0-9_]*", line):
            used[name] = True
    stale = []
    for number in range(1, len(lines) + 1):
        if not number in listed:
            continue
        missing = ""
        for quoted in re.finditer("`[^`]*`", listed[number]):
            symbol = quoted.group(0)[1:-1]
            name = symbol
            for _ in range(len(name) + 1):
                if not re.search(r"<[^<>]*>", name):
                    break
                name = re.sub(r"<[^<>]*>", "", name)
            name = re.sub(r"^.*::", "", re.sub(r"\(\)$", "", name, 1), 1)
            if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name) and not name in used:
                missing += " `" + symbol + "`"
        if missing != "":
            stale.append("line %d:%s" % (number, missing))
    if not stale:
        return []
    return [c.deny(stale, "%s lists a symbol on an include line that the file never uses - list only what it takes from the header:" % c.path())]

check("include_symbols", _include_symbols, paths = USTORE_C_SOURCES, view = "raw", patterns = {"listed": r"#\s*include.*//.*`"})
example(rejects = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <cstddef> // `std::size_t`\n\n#include <span> // `std::span`\n\ninline std::size_t width() { return sizeof(int); }\n"))
example(rejects = "include_symbols", path = "tools/probe.hpp", text = source_file("tools/probe.hpp",
        "#include <span> // `std::span`\n\n/** Callers hand over a span of keys. */\ninline int width() { return 4; }\n"))
example(rejects = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <cstddef> // `std::size_t`, `std::byte`\n\ninline std::size_t width() { return sizeof(int); }\n"))
example(rejects = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <smashtable/basic_vector.hpp> // `st::basic_vector`\n\ninline st::vector<int> empty() { return {}; }\n"))
example(accepts = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <functional> // `std::hash<key_t>`\n\ninline std::size_t hashed() { return std::hash<int> {}(4); }\n"))
example(accepts = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <cstdint> // `std::uint32_t` for the ring widths\n\ninline std::uint32_t width() { return 4; }\n"))
example(accepts = "include_symbols", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "#include <new> // placement `new`\n\ninline int* place(void* slot) { return new (slot) int(4); }\n"))
example(accepts = "include_symbols", path = "include/ustore/probe.hpp",
        head = source_file("include/ustore/probe.hpp", "#include <cstddef> // `std::size_t`\n\ninline int probe() { return 4; }\n"),
        text = source_file("include/ustore/probe.hpp", "#include <cstddef> // `std::size_t`\n\ninline int probe() { return 8; }\n"))

check("boolean_parameters", paths = ["*.hpp", "*.h", "*.c", "*.cpp", "*.cc", "*.cu", "*.cuh", "*.hip", "*.metal"], view = "raw",
      unless = ["comment", "condition"], patterns = {
    "flag": r"(^\s+|[(,]\s*)bool( const)? [a-z_][a-z0-9_]*\s*(=\s*(true|false))?\s*[,)]",
    "comment": COMMENT_OR_DOCBLOCK_LINE,
    "condition": r"bool( const)? (condition|is_satisfied)[,)]",
}, message = "{path} takes a bare bool parameter - name both states, as in\n" +
             "            `enum class ordering_t : bool { ascending_k, descending_k };`:")
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int widen(std::size_t count, bool wide) { return wide ? static_cast<int>(count) : 0; }\n"))
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int widen( bool wide) { return wide ? 8 : 4; }\n"))
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int text(std::size_t count, bool for_comment = false) { return for_comment ? 0 : static_cast<int>(count); }\n"))
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int shared_count() {\n    auto const count = [&](bool share) { return share ? 2 : 1; };\n    return count(true);\n}\n"))
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int remaining(std::size_t timeout,\n                     bool terminated) noexcept {\n    return terminated ? 0 : static_cast<int>(timeout);\n}\n"))
example(rejects = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int widen(bool const wide, int count) { return wide ? count : 0; }\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int check(bool condition) { return condition ? 0 : 1; }\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "struct probe_t {\n    bool enabled = false;\n};\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline int ready_count(int first, int second) {\n    bool const ready = first < second;\n    return ready ? 1 : 0;\n}\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline bool is_valid(int value) { return value != 0; }\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void lookup(int key, bool& found) { found = key != 0; }\n"))
example(accepts = "boolean_parameters", path = "tools/probe.hpp",
        text = source_file("tools/probe.hpp", "inline std::array<bool, 4> flags() { return std::array<bool, 4> {}; }\n"))
example(accepts = "boolean_parameters", path = "tools/probe.hpp", text = source_file("tools/probe.hpp",
        "/** Takes a count alone, where a bool wide parameter would hide the choice at every call site. */\n" +
        "inline int setup(std::size_t count) { return static_cast<int>(count); }\n"))
example(accepts = "boolean_parameters", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "enum class width_t : bool { narrow_k, wide_k };\n"))

def _abbreviated_identifiers(c):
    abbreviations = []
    in_comment = False
    walked = 0
    for hit in c.hits(["open", "close", "abbreviation"], scope = "file"):
        if hit.line == walked:
            continue
        walked = hit.line
        line, in_comment = _uncommented_block_spans(hit.text, in_comment)
        if line == None:
            continue
        if re.match(r"\s*#\s*(include|pragma)", line):
            continue
        line = re.sub(r"\"([^\"\\]|\\.)*\"|'([^'\\]|\\.)+'", " ", line)
        line = re.sub(r"/\*([^*]|\*[^/])*\*/", " ", line)
        line, in_comment = _code_before_comments(line)
        line = re.sub(r"(\.|->)\s*[A-Za-z_][A-Za-z0-9_]*", " ", line)
        if c.is_added(hit.line) and re.search(r"(^|[^A-Za-z0-9_])(lhs|rhs|opts|ok|ptr|src|dst|ctx|cfg)([^A-Za-z0-9_]|$)", line):
            abbreviations.append("%d:%s" % (hit.line, hit.text))
    if not abbreviations:
        return []
    return [c.deny(abbreviations, "\n".join([
        "%s uses an abbreviated identifier - write the whole word, like left, right, options, pointer," % c.path(),
        "            source, destination, context or configuration:",
    ]))]

# Only a line holding `/*`, `*/` or the word can change the comment state or name an abbreviation.
check("abbreviated_identifiers", _abbreviated_identifiers, paths = USTORE_C_SOURCES, view = "raw", unless = ["open", "close"],
      patterns = {"abbreviation": r"(^|[^A-Za-z0-9_])(lhs|rhs|opts|ok|ptr|src|dst|ctx|cfg)([^A-Za-z0-9_]|$)", "open": r"/\*", "close": r"\*/"})
example(rejects = "abbreviated_identifiers", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline int sum(int lhs, int right) { return lhs + right; }\n"))
example(accepts = "abbreviated_identifiers", path = "tools/probe.hpp", text = source_file("tools/probe.hpp",
        "/** Writes left and right where a textbook writes lhs and rhs. */\ninline int sum(int left, int right) { return left + right; }\n"))
example(rejects = "abbreviated_identifiers", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline char const* skip(char const* text) {\n    char const* ptr = text + 1;\n    return ptr;\n}\n"))
example(accepts = "abbreviated_identifiers", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline char* print(char* first, char* last, int value) { return std::to_chars(first, last, value).ptr; }\n"))
example(rejects = "abbreviated_identifiers", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline void copy(int const& src, int& destination) { destination = src; }\n"))
example(accepts = "abbreviated_identifiers", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "inline char const* router() { return \"src/lib.hpp\"; }\n"))

check("transport_prefixes", paths = CPP_FAMILY, view = "raw", unless = ["vendor"], patterns = {
    "bare": r"^\s*(template\s*<.*>\s*)?(struct|class|enum class|using)\s+(spdk|uring|aio|cufile)_",
    "vendor": r"\scufile_(api|descriptor|error|io_parameters|io_event|driver_properties|time_limit|handle|batch_handle)_t([^A-Za-z0-9_]|$)",
}, message = "{path} names a type after its transport alone - a transport type carries its operating system: `linux_spdk_...`:")
example(rejects = "transport_prefixes", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "struct spdk_queue_t {\n    int depth = 0;\n};\n"))
example(accepts = "transport_prefixes", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "struct linux_spdk_queue_t {\n    int depth = 0;\n};\n\nstruct cufile_io_event_t {\n    int status = 0;\n};\n"))

ENGINE_HEADERS = ["include/*.h", "include/*.hpp", "include/*.cuh", "include/*.hip", "include/*.metal"]

check("capability_masks_in_engines", paths = ENGINE_HEADERS, view = "code", unless = ["kit"], patterns = {
    "mask": r"^\s*((static|inline|constexpr)\s+)*nk_capability_t(\s+const)?\s+[A-Za-z_][A-Za-z0-9_]*\s*(;|=|\{)|" +
            r"[(,]\s*nk_capability_t(\s+const)?\s+[A-Za-z_][A-Za-z0-9_]*\s*([,)=]|$)",
    "kit": r"\scapability_k\s*=",
}, message = "{path} holds or takes a NumKong capability mask under include/; take the kits src/ picks under it:")
example(rejects = "capability_masks_in_engines", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "inline void probe(nk_capability_t mask) {}\n"))
example(accepts = "capability_masks_in_engines", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "struct probe_kit_t {\n    static constexpr nk_capability_t capability_k = nk_cap_serial_k;\n};\n"))

def _classes_out_of_engines(c):
    named = c.hits("class", scope = "file") if c.added() else []
    if not named:
        return []
    return [c.deny(named, "%s names a CPU or GPU class under include/; an engine takes the kits src/ picks per class:" % c.path())]

check("classes_out_of_engines", _classes_out_of_engines, paths = ENGINE_HEADERS, view = "code", when = "always",
      patterns = {"class": r"(^|[^A-Za-z0-9_])(cpu|gpu)_class_t|_variants_"})
example(rejects = "classes_out_of_engines", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "inline void probe(cpu_class_t kind) {}\n"))
example(accepts = "classes_out_of_engines", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "template <typename kit_>\ninline void probe(kit_ kit) {}\n"))

def _warps_carry_no_generation(c):
    if not c.added():
        return []
    stepped = []
    in_warp = False
    for line in c.hit_lines(["warp", "step", "end"]):
        in_warp = in_warp or c.has("warp", line)
        if in_warp and c.has("step", line):
            stepped.append(line)
        if c.has("end", line):
            in_warp = False
    if not stepped:
        return []
    return [c.deny(stepped, "\n".join([
        "%s calls a GPU generation's StringZilla step inside a warp type; a warp carries vendor and" % c.path(),
        "            width only, and the generation's scan kit beside it calls the step:",
    ]))]

check("warps_carry_no_generation", _warps_carry_no_generation, paths = ["*/vram_*_device.cuh", "*/vram_*_device.hip"], view = "code",
      when = "always", patterns = {
    "warp": r"struct [a-z_]*warp[a-z_]* [{]|struct hip_warp",
    "step": r"sz_[a-z0-9_]+_(ampere|hopper|blackwell[a-z]*|cdna[0-9])_\(",
    "end": r"^\};",
})
example(rejects = "warps_carry_no_generation", path = "include/@project_include_prefix@/vram_probe_device.cuh",
        text = source_file("include/@project_include_prefix@/vram_probe_device.cuh",
        "struct probe_warp_t {\n    static __device__ unsigned sum(unsigned value) { return sz_u32_lanes_sum_ampere_(value); }\n};\n"))
example(accepts = "warps_carry_no_generation", path = "include/@project_include_prefix@/vram_probe_device.cuh",
        text = source_file("include/@project_include_prefix@/vram_probe_device.cuh",
        "struct probe_warp_t {\n    static __device__ unsigned shuffle(unsigned value, unsigned lane) { return __shfl_sync(~0u, value, lane); }\n};\n" +
        "struct ampere_probe_scan_t {\n    static __device__ unsigned warp_sum(unsigned value) { return sz_u32_lanes_sum_ampere_(value); }\n};\n"))

check("substring_assertions", paths = ["*.py", "*.pyi", "*.rs", "*.go"], view = "raw", patterns = {
    "fragment": r"pytest\.raises\([^)]*match=|[\"'] in (repr|str)\(|(repr|str)\([^)]*\)\.(startswith|endswith)\(|" +
                r"\.to_string\(\)\.(contains|starts_with|ends_with)\(|\.(message|note)\.(contains|starts_with|ends_with)\(|" +
                r"strings\.(Contains|HasPrefix|HasSuffix)\([^)]*\.Error\(\)|\.Error\(\)\s*[!=]=",
}, message = "{path} asserts on a fragment of a repr, a message or a note; compare the status code, its fields, or\n" +
             "            the exception:")
example(rejects = "substring_assertions", path = "test/probe.py", text = source_file("test/probe.py",
        "import pytest\n\n\ndef test_probe_refuses(database):\n    with pytest.raises(ValueError, match=\"needs a key\"):\n        database.probe()\n"))
example(rejects = "substring_assertions", path = "golang/probe_test.go", text = source_file("golang/probe_test.go",
        "package ustore\n\nfunc TestProbe(t *testing.T) {\n\tif err := probe(); err.Error() == \"needs a key\" {\n\t\tt.Fatal(err)\n\t}\n}\n"))

def _status_notes_short(c):
    long = []
    for hit in c.hits("note"):
        if c.has("comment", hit.line):
            continue
        found = hit.text[hit.start:hit.end]
        note = found.split("\"")[1]
        words = 0 if note == "" else len(re.split(r"\s+", note))
        if words > 8 or note.endswith("."):
            long.append("    " + found)
    if not long:
        return []
    return [c.deny(long, "\n".join([
        "%s writes a status note past eight words or closed with a period; name what broke in 2 to 8" % c.path(),
        "            words of sentence case:",
    ]))]

check("status_notes_short", _status_notes_short, view = "raw", unless = ["comment"],
      paths = ["include/*.hpp", "src/*.hpp", "src/*.cpp", "src/*.cu", "src/*.cuh", "src/*.hip", "cpp/*.hpp"],
      patterns = {"note": r"status_code_t::[a-z_]+_k,\s*\"[^\"]*\"", "comment": r"^\s*(\*|//|/\*)"})
example(rejects = "status_notes_short", path = "src/probe.cpp", text = source_file("src/probe.cpp",
        "inline util::status_t probe() noexcept {\n    return {util::status_code_t::io_k, \"The queue could not read the header of the sorted run\"};\n}\n"))
example(rejects = "status_notes_short", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "inline status_t probe() noexcept { return {status_code_t::io_k, \"Header read short.\"}; }\n"))
example(accepts = "status_notes_short", path = "src/probe.cpp", text = source_file("src/probe.cpp",
        "inline util::status_t probe() noexcept {\n    return {util::status_code_t::io_k, \"A sorted run's header did not read whole\"};\n}\n"))

DEFINITION_PREFIX = r"^\s*((static|inline|constexpr|\[\[[a-z_]+\]\])\s+)*[A-Za-z_][A-Za-z0-9_:<>,]*[\s*&]+"

def _added_lines_in_bodies_of(c, definition, banned):
    """The added code lines inside the body of a function whose definition matches `definition` that match `banned`."""
    found = []
    depth = 0
    pending = False
    for number, line in enumerate(c.lines(view = "code"), 1):
        text = re.sub(r"\"(\\.|[^\"\\])*\"", "\"\"", line)
        if not depth and not pending and re.search(definition, text) and not re.match(r"\s*return\s", text):
            pending = True
        entered = depth > 0
        for index in range(len(text)):
            character = text[index]
            if pending and character == ";":
                pending = False
            elif character == "{":
                if pending:
                    pending = False
                    depth = 1
                    entered = True
                elif depth:
                    depth += 1
            elif character == "}" and depth:
                depth -= 1
        if entered and c.is_added(number) and re.search(banned, text):
            found.append("    line %d: %s" % (number, line))
    return found

FREE_IO = r"make_call_queues|unmount\s*\(|flush\s*\(|persist\s*\(|open_queue|open_ring"

def _free_io_absent(c):
    if not c.hits("free", scope = "file"):
        return []
    writes = _added_lines_in_bodies_of(c, DEFINITION_PREFIX + r"[A-Za-z_][A-Za-z0-9_]*_free\s*\(", FREE_IO)
    if not writes:
        return []
    return [c.deny(writes, "\n".join([
        "%s does I/O inside a free; a free waits for the calls naming its handle and releases" % c.path(),
        "            memory, and durability comes only from the flush verb:",
    ]))]

check("free_io_absent", _free_io_absent, paths = within(["src"], [".h", ".hpp", ".c", ".cpp", ".cu", ".cuh", ".hip"]), view = "code",
      unless = ["free"], patterns = {"io": FREE_IO, "free": DEFINITION_PREFIX + r"[A-Za-z_][A-Za-z0-9_]*_free\s*\("})
example(rejects = "free_io_absent", path = "src/probe.cpp", text = source_file("src/probe.cpp",
        "void probe_free(probe_state_t& state) noexcept {\n    [[maybe_unused]] util::status_t const flushed = state.store.flush();\n    state.memory.reset();\n}\n"))
example(rejects = "free_io_absent", path = "src/probe.cpp", text = source_file("src/probe.cpp",
        "void probe_free(probe_state_t& state) noexcept {\n    [[maybe_unused]] util::status_t const persisted = state.image.persist();\n    state.memory.reset();\n}\n"))
example(accepts = "free_io_absent", path = "src/probe.cpp", text = source_file("src/probe.cpp",
        "util::status_t probe_flush(probe_state_t& state) noexcept { return state.store.flush(); }\n\nvoid probe_free(probe_state_t& state) noexcept { state.memory.reset(); }\n"))

check("layout_asserts_absent", paths = ["*.rs", "*.mojo", "*.go", "*.py", "*.pyi", "*.zig", "*.swift", "*.cs", "*.java"], view = "raw", patterns = {
    "probe": r"offset_of!|@offsetOf|Marshal\.OffsetOf|MemoryLayout<|size_of::<|size_of\[|@sizeOf|Marshal\.SizeOf|unsafe\.(Sizeof|Offsetof)",
    "assert": r"assert|==",
}, message = "{path} asserts a struct's layout; tests never restate what the compiler already pins,\n" +
             "            and mirrors are checked field by field in review:")
example(rejects = "layout_asserts_absent", path = "rust/probe.rs", text = source_file("rust/probe.rs",
        "#[test]\nfn probe_layout() {\n    assert_eq!(offset_of!(ffi::ustore_probe_t, width), 8);\n}\n"))
example(accepts = "layout_asserts_absent", path = "rust/probe.rs",
        text = source_file("rust/probe.rs", "fn probe_stride() -> usize {\n    size_of::<Edge>() + offset_of!(Edge, source)\n}\n"))

def _struct_fields(text):
    """Each `typedef struct` of a C header by name, with its lines past comments and blank lines."""
    fields = {}
    name = ""
    for line in (text or "").split("\n"):
        if re.match(r"typedef struct [A-Za-z_][A-Za-z0-9_]* \{", line):
            name = line.split()[2]
            fields[name] = []
        if name != "" and not re.match(r"\s*($|//|/\*|\*)", line):
            fields[name].append(line)
        if name != "" and line.startswith("}"):
            name = ""
    return fields

def _struct_mirrors_staged(c):
    staged = c.changed()
    missing = []
    first = ""
    for header in c.changed(["c/%s/*.h" % c.setting("project_include_prefix")]):
        before = c.read("head", header)
        if before == None:
            continue
        previous = _struct_fields(before)
        current = _struct_fields(c.read("proposed", header))
        for name in sorted(current.keys()):
            if current[name] == previous.get(name):
                continue
            mirrors = []
            for found in c.grep("proposed", r"(^|[^A-Za-z0-9_])struct " + name + r"([^A-Za-z0-9_]|$)", ["rust/*.rs"]):
                if not found[0] in mirrors:
                    mirrors.append(found[0])
            for mirror in mirrors + c.files("proposed", ["mojo/*.mojo"]):
                if mirror.endswith(".mojo"):
                    previous_line = ""
                    found = False
                    for line in (c.read("proposed", mirror) or "").split("\n"):
                        if re.match(r"\s*struct\s", previous_line) and ("`" + name + "`") in line:
                            found = True
                        previous_line = line
                    if not found:
                        continue
                if mirror in staged:
                    continue
                if first == "":
                    first = "%s changes struct %s" % (header, name)
                missing.append("    %s in %s" % (name, mirror))
    if not missing:
        return []
    return [c.deny(missing, "\n".join([
        "%s without the bindings that lay it out by hand;" % first,
        "            stage each of them with it, checked field by field:",
    ]))]

check("struct_mirrors_staged", _struct_mirrors_staged, trigger = "tree")
example(rejects = "struct_mirrors_staged", path = "c/ustore/probe.h",
        head = {"c/ustore/probe.h": source_file("c/ustore/probe.h", "/** A probe's shape. */\ntypedef struct ustore_probe_t {\n\n    /** How wide it is. */\n    int width;\n} ustore_probe_t;\n"), "rust/probe.rs": source_file("rust/probe.rs", "/// A probe's shape.\n#[repr(C)]\npub struct ustore_probe_t {\n    /// How wide it is.\n    pub width: i32,\n}\n")},
        text = source_file("c/ustore/probe.h", "/** A probe's shape. */\ntypedef struct ustore_probe_t {\n\n    /** How wide it is. */\n    int width;\n\n" +
                                               "    /** How deep it goes. */\n    int depth;\n} ustore_probe_t;\n"),
        files = {"rust/probe.rs": source_file("rust/probe.rs", "/// A probe's shape.\n#[repr(C)]\npub struct ustore_probe_t {\n    /// How wide it is.\n    pub width: i32,\n}\n")})
example(accepts = "struct_mirrors_staged", path = "c/ustore/probe.h",
        head = {"c/ustore/probe.h": source_file("c/ustore/probe.h", "/** A probe's shape. */\ntypedef struct ustore_probe_t {\n\n    /** How wide it is. */\n    int width;\n} ustore_probe_t;\n"), "rust/probe.rs": source_file("rust/probe.rs", "/// A probe's shape.\n#[repr(C)]\npub struct ustore_probe_t {\n    /// How wide it is.\n    pub width: i32,\n}\n")},
        text = source_file("c/ustore/probe.h", "/** A probe's shape. */\ntypedef struct ustore_probe_t {\n\n    /** How wide it is. */\n    int width;\n\n" +
                                               "    /** How deep it goes. */\n    int depth;\n} ustore_probe_t;\n"),
        files = {"rust/probe.rs": source_file("rust/probe.rs", "/// A probe's shape.\n#[repr(C)]\npub struct ustore_probe_t {\n" +
                                                                "    /// How wide it is.\n    pub width: i32,\n    /// How deep it goes.\n    pub depth: i32,\n}\n")})

NEW_LOCKS = (r"\bstd::(recursive_|timed_|recursive_timed_|shared_|shared_timed_)?mutex\b|#\s*include\s*<shared_mutex>|\bfu::spin_mutex_t\b|" +
             r"\bspin_shared_mutex|\bos_unfair_lock|\bpthread_mutex|\bPyMutex")

def _new_mutexes(c):
    path = c.path()
    if not re.search("[Tt]est", path) and (path.startswith("python/") or path.startswith("cpp/")):
        return []
    # A file using fu::fair_mutex_t, even only in a comment, may include <mutex> for its lock guards.
    keys = ["lock"] if re.search(r"\bfair_mutex(_t\b|<)", c.read("proposed", path) or "") else ["lock", "mutex"]
    hits = [hit for hit in c.hits(keys) if _speaks_c_comments(path) or not c.has("comment", hit.line)]
    if not hits:
        return []
    return [c.deny(hits, "\n".join([
        "%s adds a lock other than fu::fair_mutex_t from <forkunion/locks.hpp>; ask first, or protect" % path,
        "            the state by ownership, an atomic protocol or fu::fair_mutex_t:",
    ]))]

check("new_mutexes", _new_mutexes, view = "code", unless = ["comment"],
      paths = within(["include", "src", "cpp", "c", "python"], [".h", ".hpp", ".c", ".cpp", ".cc", ".cxx", ".cu", ".cuh", ".hip", ".m", ".mm"]),
      patterns = {"lock": NEW_LOCKS, "mutex": r"#\s*include\s*<mutex>", "comment": r"^\s*(\*|/\*|//)"})
example(rejects = "new_mutexes", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "inline void probe() noexcept {\n    std::mutex guard;\n}\n"))
example(rejects = "new_mutexes", path = "src/probe.hpp", text = source_file("src/probe.hpp", "inline void probe() noexcept {\n    fu::spin_mutex_t guard;\n}\n"))
example(rejects = "new_mutexes", path = "src/probe.c",
        text = source_file("src/probe.c", "void probe(void) {\n    os_unfair_lock guard = OS_UNFAIR_LOCK_INIT;\n}\n"))
example(accepts = "new_mutexes", path = "include/@project_include_prefix@/probe.hpp", text = source_file("include/@project_include_prefix@/probe.hpp",
        "#include <mutex>\n\ninline void probe(fu::fair_mutex_t &guard, fu::fair_mutex<fu::standard_yield_t> &other) noexcept {\n" +
        "    guard.unlock();\n    other.unlock();\n}\n"))
example(accepts = "new_mutexes", path = "include/@project_include_prefix@/probe.hpp", text = source_file("include/@project_include_prefix@/probe.hpp",
        "inline int probe(int &count) noexcept {\n    // One owner, not a std::mutex, keeps this count consistent.\n    return ++count;\n}\n"))

def _warn_comment_only_diffs(c):
    comment = r"^(#|\"\"\"|$)" if any([c.path().endswith(extension) for extension in [".py", ".pyi", ".mojo"]]) else r"^(//|/\*|\*|$)"
    changed = []
    removed = []
    added = []
    for line in c.diff() + ["@@"]:
        if line.startswith("@@"):
            # A hunk that only re-indents a line pairs it out, as `git diff --ignore-all-space` hides it.
            for text in removed:
                if text in added:
                    added.remove(text)
                else:
                    changed.append(text)
            changed += added
            removed = []
            added = []
        elif line.startswith("-"):
            removed.append("".join(line[1:].split()))
        elif line.startswith("+"):
            added.append("".join(line[1:].split()))
    if not any(changed) or any([not re.match(comment, text) for text in changed]):
        return []
    print("pre-commit: warning: %s changes only whitespace and comments; a wave never re-wraps or rewords\n" % c.path() +
          "pre-commit:             comments it does not otherwise touch")
    return []

check("warn_comment_only_diffs", _warn_comment_only_diffs, view = "raw", paths = ["*.c", "*.h", "*.hpp", "*.cpp", "*.cc", "*.cu", "*.cuh", "*.hip", "*.metal", "*.rs", "*.go", "*.py", "*.pyi", "*.mojo"])
example(accepts = "warn_comment_only_diffs", path = "src/probe.cpp", head = source_file("src/probe.cpp", "int settled(void);\n"),
        text = source_file("src/probe.cpp", "int settled(void); // Answers how settled the probe is.\n"))
example(accepts = "warn_comment_only_diffs", path = "src/probe.cpp", head = source_file("src/probe.cpp", "int settled(void);\n"),
        text = source_file("src/probe.cpp", "\nint settled(void);\n"))
example(warns = "warn_comment_only_diffs", path = "src/probe.cpp", head = source_file("src/probe.cpp", "/** Settles. */\nint settled(void);\n"),
        text = source_file("src/probe.cpp", "/** Settles the probe. */\nint settled(void);\n"))
example(warns = "warn_comment_only_diffs", path = "python/probe.py", head = source_file("python/probe.py", "# Settles.\n\nSETTLED = 1\n\"\"\"Whether the probe settled.\"\"\"\n"),
        text = source_file("python/probe.py", "# Settles the probe.\n\nSETTLED = 1\n\"\"\"Whether the probe settled.\"\"\"\n"))
example(accepts = "warn_comment_only_diffs", path = "src/probe.cpp",
        head = source_file("src/probe.cpp", "#include <limits.h> // `IOV_MAX`\n\n#if USTORE_OS_POSIX_\nint settled(void);\n#endif // USTORE_OS_POSIX_\n"),
        text = source_file("src/probe.cpp", "#if USTORE_OS_POSIX_\n#include <limits.h> // `IOV_MAX`\n\nint settled(void);\n#endif // USTORE_OS_POSIX_\n"))
# Shared checks, judged with UStore's settings.

example(rejects = "identifier_words", path = "include/ustore/probe.hpp",
        text = source_file("include/ustore/probe.hpp", "struct merge_buffers_t {\n    int lent_buffer_count = 0;\n};\n"))
example(accepts = "identifier_words", path = "include/ustore/probe.hpp", text = source_file("include/ustore/probe.hpp",
        "/** The buffers a caller owns and does not borrow. */\nstruct merge_buffers_t {\n    int owned_buffer_count = 0;\n};\n"))
example(accepts = "identifier_words", path = "rust/probe.rs", text = source_file("rust/probe.rs",
        "use std::borrow::BorrowMut;\n\nfn compact<Plan: BorrowMut<u8>>(plan: &mut Plan) -> u8 { *plan.borrow_mut() }\n"))
example(rejects = "identifier_words", path = "golang/probe.go",
        text = source_file("golang/probe.go", "package ustore\n\nfunc probe(lentDevices []int) int { return len(lentDevices) }\n"))
example(rejects = "identifier_words", path = "python/ustore/probe.py",
        text = source_file("python/ustore/probe.py", "\ndef probe(contents_borrowed):\n    return contents_borrowed\n"))
example(accepts = "identifier_words", path = "python/ustore/probe.py", text = source_file("python/ustore/probe.py",
        "\ndef probe(contents):  # the caller keeps what it would otherwise borrow\n    return contents or \"nothing lent\"\n"))
example(rejects = "type_suffixes", path = "tools/probe.cpp", text = source_file("tools/probe.cpp",
        "/** Half-precision types, judged against an error bound. */\ntemplate <typename scalar_type_>\nconstexpr bool bounded_k = sizeof(scalar_type_) == 2;\n"))
example(accepts = "type_suffixes", path = "tools/probe.cpp", text = source_file("tools/probe.cpp",
        "/** Half-precision types, judged against an error bound. */\ntemplate <typename scalar_type_>\nconstexpr bool bounded = sizeof(scalar_type_) == 2;\n\n" +
        "/** The tolerance every bounded type shares. */\nconstexpr double tolerance_k = 1e-3;\n"))
example(rejects = "math_operators_spaced", path = "tools/probe.cpp",
        text = source_file("tools/probe.cpp", "int probe(int value) {\n    return value * 2; // doubles the P×V tile\n}\n"))
example(accepts = "filesystem_in_harnesses_only", path = "bench/probe.cpp", text = source_file("bench/probe.cpp", "#include <filesystem>\n"))
example(accepts = "std_collections_absent", path = "bench/probe.cpp", text = source_file("bench/probe.cpp", "#include <vector>\nstd::vector<std::pair<int, int>> probe_pairs;\n"))
example(accepts = "type_suffixes", path = "tools/probe.cpp", text = source_file("tools/probe.cpp",
        "template <typename indexes_type_>\nstd::size_t probe(u64_t seed) {\n    using key_t = typename indexes_type_::key_t;\n" +
        "    constexpr std::size_t samples_k = 32;\n    constexpr std::size_t wanted_k = 10;\n    return samples_k + wanted_k + seed;\n}\n"))
example(accepts = "abbreviations_spelled_out", path = "include/@project_include_prefix@/probe.hpp", text = source_file("include/@project_include_prefix@/probe.hpp",
        "inline char *probe(yyjson_val *value) { return yyjson_val_write(value, 0, nullptr); }\n"))
example(rejects = "citation_unversioned", path = "CITATION.cff", text = "cff-version: 1.2.0\nversion: 1.0.0\n")
example(rejects = "library_arch_flags_unnamed", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "inline static constexpr bool compiled_k = NUMKONG_ARCH_CUDA_AMPERE_;\n"))
example(accepts = "library_arch_flags_unnamed", path = "include/@project_include_prefix@/probe.hpp",
        text = source_file("include/@project_include_prefix@/probe.hpp", "#if NUMKONG_TARGET_HASWELL\ninline static constexpr bool compiled_k = true;\n#endif\n"))
example(rejects = "library_gpu_targets_unset", path = "CMakeLists.txt", text = "target_compile_definitions(probe PRIVATE NUMKONG_TARGET_CDNA3=1)\n")
example(accepts = "library_gpu_targets_unset", path = "CMakeLists.txt",
        text = "target_compile_definitions(probe PRIVATE NUMKONG_TARGET_ROCM=0 STRINGZILLA_TARGET_ROCM=0)\n")
example(rejects = "cmake_string_surgery", path = "CMakeLists.txt", text = "string(REPLACE \"a\" \"b\" probe_name_ \"${probe_source_}\")\n")
example(accepts = "cmake_string_surgery", path = "CMakeLists.txt", text = "ustore_gpu_class(probe PROBE amd probe.hip ARCHITECTURES gfx950)\n")
example(rejects = "windows_header_hygiene", path = "tools/probe.cpp", text = source_file("tools/probe.cpp",
        "#if @macro_prefix@_OS_WINDOWS_\n#define WIN32_LEAN_AND_MEAN\n#include <winsock2.h>\n#include <windows.h>\n#endif\nint probe() { return 0; }\n"))
example(rejects = "binding_reference_counts_absent", path = "python/probe.c", text = source_file("python/probe.c",
        "typedef struct probe_executor_t {\n    probe_handle_t handle;\n    atomic_size_t arenas;\n} probe_executor_t;\n"))

def _release_files(version, stale = {}):
    """Every version site a release stamps, at one version, with `stale` overriding some of them."""
    major, minor, patch = version.split("-")[0].split(".")
    files = {
        "VERSION": version + "\n",
        "Cargo.toml": "[package]\nname = \"ustore\"\nversion = \"%s\"\n" % version,
        "pixi.toml": "[workspace]\nversion = \"%s\"\n\n[package]\nversion = \"%s\"\n" % (version, version),
        "mojo/pixi.toml": "[package]\nversion = \"%s\"\n" % version,
        "c/ustore/types.h": "#define USTORE_VERSION_MAJOR %s\n#define USTORE_VERSION_MINOR %s\n#define USTORE_VERSION_PATCH %s\n" % (major, minor, patch),
    }
    files.update(stale)
    return files

example(accepts = "message_release", message = "Release: v1.1.0-rc.2\n", files = _release_files("1.1.0-rc.2"))
example(rejects = "message_release", message = "Release: v1.1.0-rc.2\n",
        files = _release_files("1.1.0-rc.2", {"Cargo.toml": "[package]\nname = \"ustore\"\nversion = \"1.1.0-rc.1\"\n"}))
example(rejects = "message_release", message = "Release: v1.1.0-rc.2\n",
        files = _release_files("1.1.0-rc.2", {"pixi.toml": "[workspace]\nversion = \"1.1.0-rc.2\"\n\n[package]\nversion = \"1.1.0-rc.1\"\n"}))
example(rejects = "message_release", message = "Release: v1.1.0\n", files = _release_files("1.1.0", {
    "c/ustore/types.h": "#define USTORE_VERSION_MAJOR 1\n#define USTORE_VERSION_MINOR 0\n#define USTORE_VERSION_PATCH 0\n",
}))
example(rejects = "message_subject", message = "Make: Bump the version\n", files = _release_files("1.1.0"))

# endregion UStore Rules
