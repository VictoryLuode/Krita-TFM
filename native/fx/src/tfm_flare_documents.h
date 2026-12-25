#pragma once

#include "tfm_flare_configuration.h"
#include <KisPart.h>
#include <KisDocument.h>
#include <KisView.h>
#include <kis_image.h>
#include <kis_node.h>
#include <kis_node_filter_interface.h>
#include <QSet>

// A reopened .kra can be projected before its view exists. Bind existing
// nodes on open and invalidate stale output once, then follow edits/resizes.
class TfmFlareDocuments final : public QObject
{
public:
    explicit TfmFlareDocuments(QObject *parent) : QObject(parent)
    {
        auto *part = KisPart::instance();
        if (!part) return;
        connect(part, &KisPart::sigDocumentAdded, this, [this](KisDocument *doc) { watchDocument(doc); });
        connect(part, &KisPart::sigViewAdded, this, [this](KisView *view) { watchDocument(view->document()); });
        for (const auto &doc : part->documents()) watchDocument(doc);
    }

private:
    static void bindNode(KisNodeSP node)
    {
        auto *filterNode = dynamic_cast<KisNodeFilterInterface *>(node.data());
        if (!filterNode) return;
        auto config = filterNode->filter();
        auto *flare = dynamic_cast<TfmFlareConfiguration *>(config.data());
        if (!flare) return;
        auto image = node->image().toStrongRef();
        if (!image) return;
        const QRect canvas = image->bounds();
        const QRect previous = flare->canvas();
        if (flare->bindCanvas(canvas) &&
            (previous.isValid() || TfmFlareConfiguration::storedCanvas(*flare) != canvas)) {
            node->setDirty(canvas);
        }
    }

    static void bindTree(KisNodeSP node)
    {
        if (!node) return;
        bindNode(node);
        for (auto child = node->firstChild(); child; child = child->nextSibling()) bindTree(child);
    }

    void watchImage(KisDocument *doc)
    {
        auto image = doc->image().toStrongRef();
        if (!image || m_images.contains(image.data())) return;
        auto *ptr = image.data();
        m_images.insert(ptr);
        connect(ptr, &QObject::destroyed, this, [this, ptr] { m_images.remove(ptr); });
        connect(ptr, &KisImage::sigNodeAddedAsync, this, [](KisNodeSP node) { bindTree(node); }, Qt::QueuedConnection);
        connect(ptr, &KisImage::sigNodeChanged, this, [](KisNodeSP node) { bindNode(node); });
        const KisImageWSP weak = image;
        connect(ptr, &KisImage::sigSizeChanged, this, [weak] {
            if (auto live = weak.toStrongRef()) bindTree(live->root());
        });
        bindTree(image->root());
    }

    void watchDocument(KisDocument *doc)
    {
        if (!doc) return;
        if (!m_documents.contains(doc)) {
            m_documents.insert(doc);
            connect(doc, &QObject::destroyed, this, [this, doc] { m_documents.remove(doc); });
            connect(doc, &KisDocument::sigLoadingFinished, this, [this, doc] { watchImage(doc); });
        }
        watchImage(doc);
    }

    QSet<KisImage *> m_images;
    QSet<KisDocument *> m_documents;
};
