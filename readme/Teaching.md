# Teaching on Ubuntu

This fork starts with a Teaching toolbar for presenting PDF slides and writing
with a pen tablet. It reuses Xournal++'s existing document and drawing tools.

## Enable the layout

Build and run this fork using [LinuxBuild.md](LinuxBuild.md) and
[Compile.md](Compile.md). A new settings profile selects **Teaching** by default.
If you already use Xournal++, select **Edit > Toolbars > Teaching**. Your saved
toolbar selection takes precedence over the new default.

There are two rows at the bottom and no top or side toolbars in this preset:

| Row | Controls |
| --- | --- |
| Writing | Pen, eraser, highlighter, laser pointer, lasso selection, hand, three stroke widths, four palette colours, colour picker, undo and redo |
| Lesson | Open, save, export PDF, previous page, page number, next page, insert page, fit page, presentation mode and sidebar toggle |

Buttons have larger stylus targets while this preset is selected. Switching to
another preset restores its normal button sizing. Custom copies of Teaching
retain the layout but use normal button sizing.

The four quick colours use palette entries 9, 8, 7 and 6. With the default
Xournal++ palette these are black, dark blue, red and dark green. They follow
the active palette if you change it. On narrow windows some tools may move
into the toolbar overflow menu; maximize the window for teaching.

## Teach a PDF lesson

1. Open a PDF with the bottom **Open** button. Export PowerPoint or LibreOffice
   slides as a PDF before opening them.
2. Press **Presentation mode** or **F5**. The default presentation settings hide
   the menu and sidebar, keep the toolbars visible and fit one page to the screen.
   Existing customized view-mode settings are respected.
3. Write, highlight or point with the laser tool. Use the previous/next buttons
   or page number control to navigate.
4. Use **Insert page** to add a working page after the current page. Its background
   follows your page template settings; use the insert button's menu to choose
   a paper background when needed.
5. Press the presentation button or **F5** again to return to the normal view.
6. Use **Save** to keep the editable `.xopp` lesson. Use **Export PDF** to create
   the copy you share with students. Save the `.xopp` file as well if you want
   to move or erase the handwriting later.

Fit-page controls are disabled during presentation because Xournal++ manages
the zoom automatically in that mode.

## Check on your tablet

After building, open a short PDF and check handwriting, pressure sensitivity,
eraser/button mappings, undo/redo, page navigation and insertion. Enter and exit
presentation mode and confirm both toolbar rows stay accessible. Switch between
Teaching and another toolbar to check that the larger button sizing follows the
selected preset. Save the lesson, reopen it and export a PDF to check that your
annotations are preserved.

This first version adds the teaching layout and larger buttons. A slide beside a
separate writing area and a second-display teacher view are future work.
