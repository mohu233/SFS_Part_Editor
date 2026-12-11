#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "editorview.h"

#include <QCoreApplication>
#include <QMenuBar>
#include <QStatusBar>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setWindowTitle(tr("SFS 零件编辑器 %1").arg(QCoreApplication::applicationVersion()));
    resize(1440, 940);
    ui->menubar->hide();
    ui->statusbar->hide();

    auto *layout = new QVBoxLayout(ui->centralwidget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new EditorView(ui->centralwidget));
}

MainWindow::~MainWindow()
{
    delete ui;
}
