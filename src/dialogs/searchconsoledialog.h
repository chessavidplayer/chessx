#ifndef SEARCHCONSOLEDIALOG_H_INCLUDED
#define SEARCHCONSOLEDIALOG_H_INCLUDED

#include "patternsearch.h"
#include <QDialog>
#include <QList>

class BoardSetupToolButton;
class BoardView;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

class SearchConsoleDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SearchConsoleDialog(const BoardX& currentBoard, QWidget* parent = nullptr);
    PatternQuery query() const;
    int searchOperator() const;

private slots:
    void slotClearBoard();
    void slotCopyCurrentBoard();
    void slotSelectPiece(Piece p);
    void slotSquareClicked(chessx::Square s, int button);
    void slotSquareDropped(chessx::Square s, Piece p);
    void slotMovePiece(chessx::Square from, chessx::Square to);

private:
    BoardX m_currentBoard;
    BoardView* m_boardView;
    Piece m_selectedPiece = Empty;
    bool m_emptyMode = false;
    bool m_mustBeEmpty[64] = {false};

    QComboBox* m_sideCombo;
    QSpinBox* m_minMoveSpin;
    QSpinBox* m_maxMoveSpin;
    QComboBox* m_modeCombo;

    QLineEdit* m_whiteEdit;
    QLineEdit* m_blackEdit;
    QCheckBox* m_ignoreColorsCheck;
    QLineEdit* m_eventEdit;
    QLineEdit* m_ecoFromEdit;
    QLineEdit* m_ecoToEdit;
    QSpinBox* m_minWhiteEloSpin = nullptr;
    QSpinBox* m_maxWhiteEloSpin = nullptr;
    QSpinBox* m_minBlackEloSpin = nullptr;
    QSpinBox* m_maxBlackEloSpin = nullptr;
    QSpinBox* m_minYearSpin;
    QSpinBox* m_maxYearSpin;
    QCheckBox* m_resWhiteCheck;
    QCheckBox* m_resDrawCheck;
    QCheckBox* m_resBlackCheck;
    QCheckBox* m_resOtherCheck;

    QSpinBox* m_minWhite[6];
    QSpinBox* m_maxWhite[6];
    QSpinBox* m_minBlack[6];
    QSpinBox* m_maxBlack[6];
    QCheckBox* m_oppBishopsCheck;
};

#endif
