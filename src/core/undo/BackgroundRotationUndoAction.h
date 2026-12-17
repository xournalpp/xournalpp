/*
 * Xournal++
 *
 * Undo action for page rotation
 *
 * @author Xournal++ Team
 * https://github.com/xournalpp/xournalpp
 *
 * @license GNU GPLv2 or later
 */

#pragma once

#include <string>  // for string

#include "model/BackgroundOrientation.h"  // for BackgroundOrientation
#include "model/PageRef.h"                // for PageRef

#include "UndoAction.h"  // for UndoAction

class Control;


class BackgroundRotationUndoAction: public UndoAction {
public:
    BackgroundRotationUndoAction(const PageRef& page, BackgroundOrientation oldBgOrient,
                                 BackgroundOrientation newBgOrient);
    ~BackgroundRotationUndoAction() override;

public:
    bool undo(Control* control) override;
    bool redo(Control* control) override;

    std::string getText() override;

private:
    bool applyRotation(Control* ctrl, BackgroundOrientation bgOrient);
    BackgroundOrientation oldBgOrient;
    BackgroundOrientation newBgOrient;
};
