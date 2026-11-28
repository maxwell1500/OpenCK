#ifndef EDITRECORDCOMMAND_H
#define EDITRECORDCOMMAND_H

#include "command.hpp"
#include "../world/record.hpp"
#include "../world/collection.hpp"


template <typename T, typename = void>
struct HasEditorId : std::false_type {};
template <typename T>
struct HasEditorId<T, std::void_t<decltype(std::declval<T&>().editorId)>> : std::true_type {};
template<typename ESXRecord>
class EditRecordCommand : public Command
{
public:
    EditRecordCommand(Collection<ESXRecord>* collection, int index,
                      const ESXRecord& originalState, const ESXRecord& newState,
                      const QString& description = QString())
        : mCollection(collection), mIndex(index), mOriginalState(originalState), mNewState(newState)
    {
        if (!description.isEmpty())
        {
            mName = description;
        }
        else
        {
            QString id = newState.editorId.isEmpty() ? "(unnamed)" : newState.editorId;
            mName = "Edit record: " + id;
        }
    }

    bool hasChanged() const
    {
        if (mOriginalState != mNewState)
            return true;
        if constexpr (HasFormComponents<ESXRecord>::value)
        {
            if (!(mOriginalState.components == mNewState.components))
                return true;
        }
        return false;
    }

    void execute() override
    {
        if (!mCollection)
        {
            return;
        }
        if constexpr (HasEditorId<ESXRecord>::value)
        {
            if (mOriginalState.editorId != mNewState.editorId)
            {
                mCollection->renameRecord(mIndex, mNewState.editorId);
            }
        }
        Record<ESXRecord>& rec = mCollection->getRecord(mIndex);
        rec.setModified(mNewState);
    }

    void undo() override
    {
        if (!mCollection)
        {
            return;
        }
        if constexpr (HasEditorId<ESXRecord>::value)
        {
            if (mOriginalState.editorId != mNewState.editorId)
            {
                mCollection->renameRecord(mIndex, mOriginalState.editorId);
            }
        }
        Record<ESXRecord>& rec = mCollection->getRecord(mIndex);
        rec.setModified(mOriginalState);
    }

    QString name() const override
    {
        return mName;
    }

private:
    Collection<ESXRecord>* mCollection;
    int mIndex;
    ESXRecord mOriginalState;
    ESXRecord mNewState;
    QString mName;
};

#endif // EDITRECORDCOMMAND_H
