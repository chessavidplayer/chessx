#include "searchconsoledialog.h"
#include "boardsetuptoolbutton.h"
#include "boardview.h"
#include "filter.h"
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

using namespace chessx;

SearchConsoleDialog::SearchConsoleDialog(const BoardX& currentBoard, QWidget* parent)
    : QDialog(parent), m_currentBoard(currentBoard)
{
    setWindowTitle(tr("Search Console & Pattern Finder"));
    resize(620, 440);

    auto* mainLayout = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);
    mainLayout->addWidget(tabs);

        // --- TAB 1: Pattern & Partial Board ---
    auto* patternTab = new QWidget(this);
    auto* patLayout = new QHBoxLayout(patternTab);

    m_boardView = new BoardView(patternTab);
    m_boardView->configure();
    m_boardView->setFlags(BoardView::IgnoreSideToMove | BoardView::SuppressGuessMove | BoardView::AllowCopyPiece);
    m_boardView->showMoveIndicator(false);
    m_boardView->showCoordinates(true);
    m_boardView->setFixedSize(320, 320);
    m_boardView->resize(320, 320);
    m_boardView->setBoard(BoardX());
    patLayout->addWidget(m_boardView, 1);

    auto* rightPanel = new QVBoxLayout();
    auto* paletteGrid = new QGridLayout();
    auto* btnGroup = new QButtonGroup(this);
    btnGroup->setExclusive(true);

    const_cast<BoardTheme&>(m_boardView->theme()).setSize(QSize(36, 36));
    for (int piece = WhiteKing; piece <= BlackPawn; ++piece)
    {
        auto* btn = new QToolButton(patternTab);
        btn->setCheckable(true);
        btn->setFixedSize(36, 36);
        btn->setIconSize(QSize(28, 28));
        btn->setStyleSheet(QStringLiteral("QToolButton { background-color: lightgray; } QToolButton:checked { background-color: yellow; }"));
        QPixmap pm = m_boardView->theme().piece(static_cast<Piece>(piece));
        if (!pm.isNull())
        {
            btn->setIcon(QIcon(pm));
        }
        btnGroup->addButton(btn);
        paletteGrid->addWidget(btn, (piece - 1) % 6, piece >= BlackKing ? 1 : 0);
        connect(btn, &QToolButton::clicked, this, [this, piece]() {
            m_emptyMode = false;
            m_selectedPiece = static_cast<Piece>(piece);
        });
    }
    rightPanel->addLayout(paletteGrid);

    auto* btnEmptySq = new QToolButton(patternTab);
    btnEmptySq->setText(tr("Empty Square (X)"));
    btnEmptySq->setCheckable(true);
    btnEmptySq->setStyleSheet(QStringLiteral("QToolButton { background-color: lightgray; padding: 4px; } QToolButton:checked { background-color: yellow; }"));
    btnGroup->addButton(btnEmptySq);
    rightPanel->addWidget(btnEmptySq);
    connect(btnEmptySq, &QToolButton::clicked, this, [this]() {
        m_emptyMode = true;
        m_selectedPiece = Empty;
    });

    auto* btnClear = new QPushButton(tr("Clear Board (All Squares Empty)"), patternTab);
    auto* btnCopyCur = new QPushButton(tr("Copy Current Board"), patternTab);
    rightPanel->addWidget(btnClear);
    rightPanel->addWidget(btnCopyCur);

    auto* hintLabel = new QLabel(tr("Select a piece or 'Empty Square (X)', then click board squares to place/toggle."), patternTab);
    hintLabel->setWordWrap(true);
    rightPanel->addWidget(hintLabel);

    auto* posForm = new QFormLayout();
    m_sideCombo = new QComboBox(patternTab);
    m_sideCombo->addItems({tr("Any side to move"), tr("White to move"), tr("Black to move")});
    posForm->addRow(tr("Side:"), m_sideCombo);

    auto* moveRangeRow = new QHBoxLayout();
    m_minMoveSpin = new QSpinBox(patternTab);
    m_minMoveSpin->setRange(1, 999);
    m_minMoveSpin->setValue(1);
    m_maxMoveSpin = new QSpinBox(patternTab);
    m_maxMoveSpin->setRange(1, 999);
    m_maxMoveSpin->setValue(999);
    moveRangeRow->addWidget(m_minMoveSpin);
    moveRangeRow->addWidget(new QLabel(tr("to"), patternTab));
    moveRangeRow->addWidget(m_maxMoveSpin);
    posForm->addRow(tr("Moves:"), moveRangeRow);
    rightPanel->addLayout(posForm);
    rightPanel->addStretch();
    patLayout->addLayout(rightPanel);
    tabs->addTab(patternTab, tr("Pattern & Board"));
        
    // --- TAB 2: Game Data ---
    auto* dataTab = new QWidget(this);
    auto* dataForm = new QFormLayout(dataTab);
    m_whiteEdit = new QLineEdit(dataTab);
    m_blackEdit = new QLineEdit(dataTab);
    m_ignoreColorsCheck = new QCheckBox(tr("Ignore colors"), dataTab);
    m_eventEdit = new QLineEdit(dataTab);
    m_ecoFromEdit = new QLineEdit(dataTab);
    m_ecoToEdit = new QLineEdit(dataTab);
    m_ecoFromEdit->setMaxLength(3);
    m_ecoToEdit->setMaxLength(3);

    auto* ecoRow = new QHBoxLayout();
    ecoRow->addWidget(m_ecoFromEdit);
    ecoRow->addWidget(new QLabel(tr("to"), dataTab));
    ecoRow->addWidget(m_ecoToEdit);

m_minWhiteEloSpin = new QSpinBox(dataTab);
m_maxWhiteEloSpin = new QSpinBox(dataTab);
m_minWhiteEloSpin->setRange(0, 4000);
m_maxWhiteEloSpin->setRange(0, 4000);
auto* whiteEloRow = new QHBoxLayout();
whiteEloRow->addWidget(m_minWhiteEloSpin);
whiteEloRow->addWidget(new QLabel(tr("to"), dataTab));
whiteEloRow->addWidget(m_maxWhiteEloSpin);

m_minBlackEloSpin = new QSpinBox(dataTab);
m_maxBlackEloSpin = new QSpinBox(dataTab);
m_minBlackEloSpin->setRange(0, 4000);
m_maxBlackEloSpin->setRange(0, 4000);
auto* blackEloRow = new QHBoxLayout();
blackEloRow->addWidget(m_minBlackEloSpin);
blackEloRow->addWidget(new QLabel(tr("to"), dataTab));
blackEloRow->addWidget(m_maxBlackEloSpin);

    m_minYearSpin = new QSpinBox(dataTab);
    m_maxYearSpin = new QSpinBox(dataTab);
    m_minYearSpin->setRange(0, 2100);
    m_maxYearSpin->setRange(0, 2100);
    auto* yearRow = new QHBoxLayout();
    yearRow->addWidget(m_minYearSpin);
    yearRow->addWidget(new QLabel(tr("to"), dataTab));
    yearRow->addWidget(m_maxYearSpin);

    auto* resRow = new QHBoxLayout();
    m_resWhiteCheck = new QCheckBox(QStringLiteral("1-0"), dataTab);
    m_resDrawCheck = new QCheckBox(QStringLiteral("1/2-1/2"), dataTab);
    m_resBlackCheck = new QCheckBox(QStringLiteral("0-1"), dataTab);
    m_resOtherCheck = new QCheckBox(QStringLiteral("*"), dataTab);
    m_resWhiteCheck->setChecked(true);
    m_resDrawCheck->setChecked(true);
    m_resBlackCheck->setChecked(true);
    m_resOtherCheck->setChecked(true);
    resRow->addWidget(m_resWhiteCheck);
    resRow->addWidget(m_resDrawCheck);
    resRow->addWidget(m_resBlackCheck);
    resRow->addWidget(m_resOtherCheck);

    dataForm->addRow(tr("White:"), m_whiteEdit);
    dataForm->addRow(tr("Black:"), m_blackEdit);
    dataForm->addRow(QString(), m_ignoreColorsCheck);
    dataForm->addRow(tr("Event:"), m_eventEdit);
    dataForm->addRow(tr("ECO:"), ecoRow);
    dataForm->addRow(tr("White Elo:"), whiteEloRow);
    dataForm->addRow(tr("Black Elo:"), blackEloRow);
    dataForm->addRow(tr("Year:"), yearRow);
    dataForm->addRow(tr("Result:"), resRow);
    tabs->addTab(dataTab, tr("Game Data"));

    // --- TAB 3: Material ---
    auto* matTab = new QWidget(this);
    auto* matLayout = new QVBoxLayout(matTab);
    auto* matGrid = new QGridLayout();
    const QStringList pNames = {tr("King"), tr("Queen"), tr("Rook"), tr("Bishop"), tr("Knight"), tr("Pawn")};
    matGrid->addWidget(new QLabel(tr("Piece"), matTab), 0, 0);
    matGrid->addWidget(new QLabel(tr("White Min"), matTab), 0, 1);
    matGrid->addWidget(new QLabel(tr("White Max"), matTab), 0, 2);
    matGrid->addWidget(new QLabel(tr("Black Min"), matTab), 0, 3);
    matGrid->addWidget(new QLabel(tr("Black Max"), matTab), 0, 4);

    for (int i = 0; i < 6; ++i)
    {
        matGrid->addWidget(new QLabel(pNames[i], matTab), i + 1, 0);
        auto makeSpin = [&]() {
            auto* s = new QSpinBox(matTab);
            s->setRange(-1, 16);
            s->setSpecialValueText(tr("Any"));
            s->setValue(-1);
            return s;
        };
        m_minWhite[i] = makeSpin();
        m_maxWhite[i] = makeSpin();
        m_minBlack[i] = makeSpin();
        m_maxBlack[i] = makeSpin();
        matGrid->addWidget(m_minWhite[i], i + 1, 1);
        matGrid->addWidget(m_maxWhite[i], i + 1, 2);
        matGrid->addWidget(m_minBlack[i], i + 1, 3);
        matGrid->addWidget(m_maxBlack[i], i + 1, 4);
    }
    matLayout->addLayout(matGrid);
    m_oppBishopsCheck = new QCheckBox(tr("Opposite-colored bishops"), matTab);
    matLayout->addWidget(m_oppBishopsCheck);
    matLayout->addStretch();
    tabs->addTab(matTab, tr("Material"));

    // --- Bottom Bar ---
    auto* bottomRow = new QHBoxLayout();
    m_modeCombo = new QComboBox(this);
    m_modeCombo->addItem(tr("Search whole database"), FilterOperator::NullOperator);
    m_modeCombo->addItem(tr("Find in current filter"), FilterOperator::And);
    m_modeCombo->addItem(tr("Add to current filter"), FilterOperator::Or);
    m_modeCombo->addItem(tr("Remove from current filter"), FilterOperator::Remove);
    bottomRow->addWidget(new QLabel(tr("Mode:"), this));
    bottomRow->addWidget(m_modeCombo);
    bottomRow->addStretch();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Find"));
    bottomRow->addWidget(buttons);
    mainLayout->addLayout(bottomRow);

    connect(btnClear, &QPushButton::clicked, this, &SearchConsoleDialog::slotClearBoard);
    connect(btnCopyCur, &QPushButton::clicked, this, &SearchConsoleDialog::slotCopyCurrentBoard);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_boardView, &BoardView::clicked, this, [this](Square s, int btn, QPoint, Square) { slotSquareClicked(s, btn); });
    connect(m_boardView, &BoardView::pieceDropped, this, &SearchConsoleDialog::slotSquareDropped);
    connect(m_boardView, &BoardView::moveMade, this, [this](Square f, Square t, int) { slotMovePiece(f, t); });
}
static void applyMustBeEmptyHighlights(BoardX& b, const bool mustBeEmpty[64])
{
    QStringList marks;
    for (int sq = 0; sq < 64; ++sq)
    {
        if (mustBeEmpty[sq])
        {
            marks << QStringLiteral("R%1%2").arg(QChar('a' + (sq % 8))).arg((sq / 8) + 1);
        }
    }
    b.setSquareAnnotation(marks.join(QLatin1Char(',')));
}

void SearchConsoleDialog::slotClearBoard()
{
    m_boardView->setBoard(BoardX());
    for (int i = 0; i < 64; ++i)
    {
        m_mustBeEmpty[i] = false;
        
    }
}

void SearchConsoleDialog::slotCopyCurrentBoard()
{
    m_boardView->setBoard(m_currentBoard);
    for (int i = 0; i < 64; ++i)
    {
        m_mustBeEmpty[i] = false;
        
    }
}

void SearchConsoleDialog::slotSelectPiece(Piece p)
{
    m_selectedPiece = p;
}

void SearchConsoleDialog::slotSquareClicked(Square s, int button)
{
    BoardX b = m_boardView->board();
    if ((button & Qt::MiddleButton) || ((button & Qt::LeftButton) && m_emptyMode))
    {
        b.setAt(s, Empty);
        m_mustBeEmpty[s] = !m_mustBeEmpty[s];
        applyMustBeEmptyHighlights(b, m_mustBeEmpty);
        m_boardView->setBoard(b);
        return;
    }

    Piece p = m_selectedPiece;
    if (button & Qt::RightButton)
    {
        if (p >= BlackKing)
        {
            p = static_cast<Piece>(p - (BlackKing - WhiteKing));
        }
        else if (p != Empty)
        {
            p = static_cast<Piece>(p + (BlackKing - WhiteKing));
        }
    }

    m_mustBeEmpty[s] = false;
    b.setAt(s, b.pieceAt(s) == p ? Empty : p);
    applyMustBeEmptyHighlights(b, m_mustBeEmpty);
    m_boardView->setBoard(b);
}

void SearchConsoleDialog::slotSquareDropped(Square s, Piece p)
{
    BoardX b = m_boardView->board();
    m_mustBeEmpty[s] = false;
    b.setAt(s, p);
    applyMustBeEmptyHighlights(b, m_mustBeEmpty);
    m_boardView->setBoard(b);
}

void SearchConsoleDialog::slotMovePiece(Square from, Square to)
{
    BoardX b = m_boardView->board();
    Piece p = b.pieceAt(from);
    b.removeFrom(from);
    m_mustBeEmpty[from] = false;
    m_mustBeEmpty[to] = false;
    b.setAt(to, p);
    applyMustBeEmptyHighlights(b, m_mustBeEmpty);
    m_boardView->setBoard(b);
}

int SearchConsoleDialog::searchOperator() const
{
    return m_modeCombo->currentData().toInt();
}

PatternQuery SearchConsoleDialog::query() const
{
    PatternQuery q;
    BoardX b = m_boardView->board();
    for (int sq = 0; sq < 64; ++sq)
    {
        q.board[sq] = b.pieceAt(static_cast<Square>(sq));
        q.mustBeEmpty[sq] = (q.board[sq] == Empty) && m_mustBeEmpty[sq];
    }

    q.sideToMove = m_sideCombo->currentIndex();
    q.minMove = m_minMoveSpin->value();
    q.maxMove = m_maxMoveSpin->value();

    q.whiteName = m_whiteEdit->text().trimmed();
    q.blackName = m_blackEdit->text().trimmed();
    q.ignoreColors = m_ignoreColorsCheck->isChecked();
    q.eventName = m_eventEdit->text().trimmed();
    q.ecoFrom = m_ecoFromEdit->text().trimmed();
    q.ecoTo = m_ecoToEdit->text().trimmed();
    q.minWhiteElo = m_minWhiteEloSpin->value();
    q.maxWhiteElo = m_maxWhiteEloSpin->value();
    q.minBlackElo = m_minBlackEloSpin->value();
    q.maxBlackElo = m_maxBlackEloSpin->value();
    q.minYear = m_minYearSpin->value();
    q.maxYear = m_maxYearSpin->value();
    q.resWhiteWin = m_resWhiteCheck->isChecked();
    q.resDraw = m_resDrawCheck->isChecked();
    q.resBlackWin = m_resBlackCheck->isChecked();
    q.resOther = m_resOtherCheck->isChecked();

    for (int i = 0; i < 6; ++i)
    {
        q.minWhite[i] = m_minWhite[i]->value();
        q.maxWhite[i] = m_maxWhite[i]->value();
        q.minBlack[i] = m_minBlack[i]->value();
        q.maxBlack[i] = m_maxBlack[i]->value();
    }
    q.oppositeColoredBishops = m_oppBishopsCheck->isChecked();
    return q;
}
