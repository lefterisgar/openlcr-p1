from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
LINK = re.compile(r"\[[^\]]*\]\(([^)]+)\)")


def markdown_files():
    return sorted(p for p in ROOT.rglob("*.md") if ".git" not in p.parts)


def relative_links(path):
    for raw in LINK.findall(path.read_text(encoding="utf-8")):
        target = raw.strip()
        if target.startswith("<") and target.endswith(">"):
            target = target[1:-1]
        if target.startswith(("http://", "https://", "mailto:", "#")):
            continue
        target_path = target.split("#", 1)[0]
        if target_path:
            yield target, (path.parent / target_path).resolve()


class DocumentationTests(unittest.TestCase):
    def test_relative_markdown_links_resolve(self):
        for doc in markdown_files():
            for target, resolved in relative_links(doc):
                with self.subTest(doc=str(doc.relative_to(ROOT)), target=target):
                    self.assertTrue(resolved.exists(),
                                    f"{doc.relative_to(ROOT)} -> {target}")

    def test_docs_index_lists_every_document(self):
        docs = (ROOT / "docs").resolve()
        index = docs / "README.md"
        indexed = {resolved for _, resolved in relative_links(index)
                   if resolved.is_relative_to(docs)}
        documents = {p.resolve() for p in docs.rglob("*.md") if p.resolve() != index}
        self.assertEqual(documents - indexed, set())

    def test_root_readme_links_component_guides(self):
        linked = {resolved for _, resolved in relative_links(ROOT / "README.md")}
        for path in ("docs/README.md", "docs/development.md",
                     "firmware/README.md", "tools/README.md",
                     "docs/recovery.md"):
            self.assertIn((ROOT / path).resolve(), linked)

    def test_no_old_tooling_paths_in_markdown(self):
        stale = ("docs/tooling.md", "firmware/flash.py", "firmware/build.py",
                 "lcrp1.py")
        for doc in markdown_files():
            text = doc.read_text(encoding="utf-8")
            for item in stale:
                with self.subTest(doc=str(doc.relative_to(ROOT)), stale=item):
                    self.assertNotIn(item, text)


if __name__ == "__main__":
    unittest.main()
