# Ink Commander

A file manager with two panels for PocketBook readers, in the manner of Double Commander. One panel is shown with the reader upright, the other one is a touch on its header away. Both can be shown one above the other, or side by side with the reader held sideways (More, View). Unofficial, not affiliated with PocketBook.

Tested on the PB634. Whether a moved or renamed book keeps its page and bookmarks has not been checked yet, so try that on a copy first.

- Copy and move from the panel with the black header to the other one, rename, make folders, open books.
- Search by a part of the name in all folders, also without accents.
- Favorite folders under the star, and a list of what takes up space.
- Rename many files at once: “Author - Title” from the data of the books, or replace a part of the names. The new names are shown first.
- Files as a list, with details in one line, or as pictures with the covers of books. The button next to the star switches it, for each panel alone.
- Icons by the type of the file: books, PDF, texts, web pages, pictures, music, archives, programs, settings and fonts.
- Dark mode as it is set in the reader (firmware 6.8 or newer). Covers and pictures keep their look.
- Each panel sorted by name, date, size or type.
- Deleted and replaced files go to a trash and can be brought back.
- A copy gets its name only when it is complete, so Cancel or an empty battery leaves no half of a book.
- The folder `system` cannot be changed; it and `applications` are hidden until you switch them on.
- English, Slovak, Czech, German, Polish, French, Spanish and Italian.

## Installation

From [PB Community Market](https://github.com/misko903/pocketbook-market), or unpack `ink-commander-pocketbook.zip` from the latest release into the root of the reader's storage.

The log is in `system/config/ink-commander/ink-commander.log`, the trash in `system/ink-commander/trash`. Empty the trash before you remove the application.

## Building

- Tests: `cmake -B build && cmake --build build && ./build/tests`
- The screens on a PC: `tools/simulator/build.sh`
- For the reader: see `.github/workflows/build.yml`. A tag `vX.Y.Z` attaches the package to the release.

## License

GPL-3.0. The simulator comes from [POCKETBOOK-APPS](https://github.com/eVersor-HN/POCKETBOOK-APPS) (MIT, see `tools/simulator/LICENSE`).
