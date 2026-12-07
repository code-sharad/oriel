#include "screenshare.h"

ScreenShare::ScreenShare(QObject *parent) : QObject(parent) {}

QAbstractListModel *ScreenShare::screens() const {
    // A default-constructed request has no controller behind its models;
    // asking it for one would dereference null.
    return m_active ? m_request.screensModel() : nullptr;
}

QAbstractListModel *ScreenShare::windows() const {
    return m_active ? m_request.windowsModel() : nullptr;
}

void ScreenShare::begin(const QWebEngineDesktopMediaRequest &request) {
    // A second request supersedes the first; let the page know the old one
    // was not answered.
    if (m_active)
        m_request.cancel();
    m_request = request;
    m_active = true;
    emit changed();
}

void ScreenShare::selectScreen(int row) {
    if (m_active && row >= 0) {
        if (auto *model = m_request.screensModel())
            m_request.selectScreen(model->index(row, 0));
    }
    reset();
}

void ScreenShare::selectWindow(int row) {
    if (m_active && row >= 0) {
        if (auto *model = m_request.windowsModel())
            m_request.selectWindow(model->index(row, 0));
    }
    reset();
}

void ScreenShare::cancel() {
    if (m_active)
        m_request.cancel();
    reset();
}

void ScreenShare::reset() {
    m_active = false;
    m_request = QWebEngineDesktopMediaRequest();
    emit changed();
}
