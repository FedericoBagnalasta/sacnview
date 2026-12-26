// Copyright 2016 Tom Steer
// http://www.tomsteer.net
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef SACNSENDER_H
#define SACNSENDER_H

#include "consts.h"
#include "e1_11.h"
#include "sacnsocket.h"
#include "securesacn.h"
#include "streamcommon.h"
#include "streamingacn.h"
#include "tock.h"
#include <QMutex>
#include <Qt>
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <vector>

class QTimer;
class sACNSynchronizationTX;

class sACNSentUniverse : public QObject
{
    Q_OBJECT
public:

    // How long the flat 0xDD values are sent after switching to PER_SOURCE while sending
    // (see setPriorityMode): longer than the E1.31 network data loss timeout used by
    // receivers for the 0xDD stream
    static constexpr int PAP_HANDOVER_MS = E131_NETWORK_DATA_LOSS_TIMEOUT + 500;

    // Constructor
    sACNSentUniverse(int universe);
    virtual ~sACNSentUniverse();

public slots:
    /**
     * @brief setLevel sets a single level in the universe
     * @param address - the address to set, 0-based (0-511)
     * @param value - the value to set (0-255)
     */
    void setLevel(quint16 address, quint8 value);
    /**
     * @brief setLevelRange sets a level range
     * @param start - start address, 0-based (0-511)
     * @param end - end address, 0-based (0-511)
     * @param value - level to set (0-255)
     */
    void setLevelRange(quint16 start, quint16 end, quint8 value);
    /**
     * @brief setLevel sets a level range
     * @param data - pointer to a data array
     */
    void setLevel(const quint8 * data, int len, int start = 0);
    /**
     * @brief setLevel sets a level range
     * @param data - QByteArray of levels
     */
    void setLevel(const QByteArray& data);
    /**
     * @brief sets a vertical bar on a 16x32 grid for the universe
     */
    void setVerticalBar(quint16 index, quint8 level);
    /**
     * @brief sets a horizontal bar on a 16x32 grid for the universe
     */
    void setHorizontalBar(quint16 index, quint8 level);

    /**
     * @brief setName sets the universe name
     * @param name the name to set
     */
    void setName(const QString & name);
    QString name() { return m_name; }

    /**
     * @brief setPriorityMode - sets the priority mode of sACN to transmit, per-universe or per-address
     * Can be changed while sending:
     * - to PER_ADDRESS: the per-address priority (0xDD) stream starts immediately;
     * - to PER_SOURCE: the 0xDD values become all equal to the per-source priority (receivers
     *   behave as per-source at once), are kept for PAP_HANDOVER_MS, then the 0xDD stream stops
     *   silently (no Stream_Terminated, which would put the whole source in data loss).
     * @param mode - the mode to use
     */
    void setPriorityMode(PriorityMode mode);
    PriorityMode priorityMode() const { return m_priorityMode; }
    /**
     * @brief setPerChannelPriorities - sets the per-channel priority data for the source
     *
     * The new priorities are only sent if setPriorityMode() was previously called with PER_ADDRESS.
     *
     * @param priorities - a pointer to an array of priority values, must be 512 bytes. This array
     * is copied to the sender's internal buffer.
     */
    void setPerChannelPriorities(quint8 * priorities);
    // Requested per-address priorities (kept also in per-source mode)
    const std::array<quint8, MAX_DMX_ADDRESS> & perChannelPriorities() const { return m_papValues; }
    /**
     * @brief setPerSourcePriority - sets the per-source priority for the source
     * @param priority - the priority value
     */
    void setPerSourcePriority(quint8 priority);
    quint8 perSourcePriority() { return m_priority; }
    /**
     * @brief startSending - starts sending for the selected universe
     * @param (Optional) preview - set the preview flag?
     * @param (Optional) levels - levels of the first packet (without them it goes out with all 0)
     */
    void startSending(bool preview = false, const QByteArray & levels = QByteArray());
    /**
     * @brief stopSending - stops sending for the selected universe
     * @param terminate - true: 3 packets with Stream_Terminated, as E1.31 requires.
     * false: the streams stop silently and receivers detect the loss after their
     * data loss timeout (fault injection, roadmap R5.1).
     */
    void stopSending(bool terminate = true);
    bool isSending() const { return m_isSending; }
    /**
     * @brief setPreview - Preview_Data option bit, also while sending (0x00 and 0xDD packets)
     */
    void setPreview(bool preview);
    bool isPreview() const { return m_preview; }

    // Fault injection on the streams of the source (roadmap R4.2, docs/pap-avanzato.md).
    // Suspended: the stream sends nothing, not even keep-alives, without Stream_Terminated;
    // receivers see a data loss after their timeout. Both suspensions end with stopSending().
    void setDmxSuspended(bool suspended); // 0x00: e.g. a source that sends only 0xDD
    bool isDmxSuspended() const { return m_dmxSuspended; }
    void setPapSuspended(bool suspended); // 0xDD: silent stop of the priorities, no handover
    bool isPapSuspended() const { return m_papSuspended; }
    // At start, the 0x00 stream waits this long (ms): the 0xDD goes out first. 0 = no wait
    void setDmxStartDelay(int ms) { m_dmxStartDelayMs = std::max(0, ms); }
    int dmxStartDelay() const { return m_dmxStartDelayMs; }
    // Slot count of the 0xDD packets, 0 = as the 0x00 packets. A running 0xDD stream restarts
    // silently with the new size
    void setPapSlotCount(quint16 count);
    quint16 papSlotCount() const { return m_papSlotCount; }
    // Keep-alive rate of the 0xDD stream (Hz), 0 = default (E1.11 minimum refresh rate)
    void setPapRate(float hz);
    float papRate() const { return m_papRate; }
    // Fault injection on the source (roadmap R5, docs/fault-injection.md), only while sending:
    // R5.3 both streams stop for ms milliseconds without Stream_Terminated, then go on
    void pause(int ms);
    // R5.2 3 Stream_Terminated packets on 0x00, then the source goes on after gapMs with the same
    // CID, levels and priorities. The 0xDD stream (if any) is paused meanwhile, without
    // Stream_Terminated, and resumes about with the 0x00
    void terminateAndResume(int gapMs);
    // R5.5 one-shot sequence anomaly on the next 0x00 packet(s) (see CStreamServer::SequenceFault)
    void injectSequenceFault(int fault, int value = 1);
    /**
     * @brief setUnicastAddress - sets the address to unicast data to
     * @param Address - a QHostAddress, default QHostAddress means multicast
     */
    void setUnicastAddress(const QHostAddress & address) { m_unicastAddress = address; }
    /**
     * @brief setProtocolVersion - sets the protocol version
     * @param version - draft or release
     */
    void setProtocolVersion(StreamingACNProtocolVersion version);
    /**
     * @brief copyLevels - copies the current output levels
     * @param dest - destination to copy to, uint8 array, must be 512 long
     */
    void copyLevels(quint8 * dest);

    /**
     * @brief setUniverse - set the universe of this sender. If active this will stop
     * and restart the source
     * @param universe - new universe.
     */
    void setUniverse(int universe);
    int universe() { return m_universe; }

    /**
     * @brief setSynchronizationAddress - set the Synchronization address of this sender.
     * @param address - new address.
     */
    void setSynchronization(quint16 address);
    int synchronization() { return m_synchronization; }

    /**
     * @brief setForceSync - set the E1.31 Force_Synchronization option bit (options bit 5).
     * It tells receivers what to do when synchronization is lost (E1.31-2018 6.2.6):
     * false (0) = keep waiting for sync packets before updating, true (1) = revert to
     * unsynchronized operation and process the next data packets immediately.
     * Only sent while the universe is synchronized (ratified E1.31, DMX start code);
     * can be changed while sending.
     * @param force - Force_Synchronization bit value
     */
    void setForceSync(bool force);
    bool forceSync() const { return m_forceSync; }

    /**
     * @brief setCID - set the CID of this sender.
     * If active this will stop and restart the source
     * @param cid - new CID.
     */
    void setCID(CID cid);
    CID cid() { return m_cid; }

    /**
     * @brief setSlotCount - set the Slot Count of this sender.
     * If active this will stop and restart the source
     * @param slotCount - new slotCount.
     */
    void setSlotCount(quint16 slotCount);
    quint16 slotCount() { return m_slotCount; }

    /**
     * @brief setSecurePassword - set the secure password, if used, of this sender
     * @param password - new Password
     */
    void setSecurePassword(const QString & password);
    const QString & getSecurePassword() { return m_password; }

    /**
     * @brief setSendFrequency - set minimum and maximum data send frequency
     * @param minimum - minimum FPS
     * @param maximum - maximum FPS
     */
    void setSendFrequency(float minimum, float maximum);
    // false: the transmit timeout of the Preferences does not stop this source (from the next start)
    void setTransmitTimeoutEnabled(bool enabled) { m_transmitTimeoutEnabled = enabled; }
    std::pair<float, float> getBackgrounRefreshFrequency() const { return std::pair(m_minSendFreq, m_maxSendFreq); }

signals:
    /**
     * @brief sendingTimeout is emitted when the source stops sending
     * due to the send timeout setting
     */
    void sendingTimeout();

    /**
     * @brief universeChange is emitted when the source changes universe
     */
    void universeChange();

    /**
     * @brief synchronizationChange is emitted when the source changes Synchronization address
     */
    void synchronizationChange();

    /**
     * @brief forceSyncChange is emitted when the Force_Synchronization option changes
     */
    void forceSyncChange();

    /**
     * @brief cidChange is emitted when the source changes CID
     */
    void cidChange();

    /**
     * @brief slotCount is emitted when the source changes slot count
     */
    void slotCountChange();

    /**
     * @brief passwordChange is emitted when the source changes password
     */
    void passwordChange();

    /**
     * @brief sendFrequencyChange is emitted when the source changes minimum or maximum data send frequency
     */
    void sendFrequencyChange();

private slots:
    void doTimeout();
    // End of the PER_ADDRESS -> PER_SOURCE handover: stop the 0xDD stream silently
    void endPapHandover();
    // End of the start delay of the 0x00 stream (setDmxStartDelay)
    void endDmxStartDelay();

private:

    // Stop and start again (new universe, CID, slot count) keeping the levels sent and the
    // suspensions; sameStream (same CID and universe): removed without Stream_Terminated
    void restartSending(quint16 slotsSent, bool sameStream);
    QByteArray m_startLevels; // levels written by startSending() before the first packet

    bool m_isSending;
    // The handle for the CStreamServer universe
    uint m_handle;
    // The handle for the CStreamServer universe of priority data
    uint m_priorityHandle;
    // The pointer to the data
    quint8 * m_slotData;
    // Number of slots
    quint16 m_slotCount;
    // The priority
    quint8 m_priority;
    // Source name
    QString m_name;
    // Universe
    quint16 m_universe;
    // FX speed
    int m_fx_speed;
    // The CID
    CID m_cid;
    // Priority mode
    PriorityMode m_priorityMode;
    // Per-channel priorities: send buffer of the 0xDD universe (nullptr when not active)
    quint8 * m_perChannelPriorities;
    // Requested per-address priorities, kept also when the 0xDD stream is not active
    std::array<quint8, MAX_DMX_ADDRESS> m_papValues;
    // True while the 0xDD universe exists in CStreamServer (m_priorityHandle valid)
    bool m_priorityActive;
    // Running during the PER_ADDRESS -> PER_SOURCE handover (flat 0xDD values)
    QTimer * m_papHandoverTimer;
    // Preview (blind) option of the current transmission, reused for a 0xDD stream created later
    bool m_preview;
    // Fault injection (R4.2)
    bool m_dmxSuspended = false;
    bool m_papSuspended = false;
    int m_dmxStartDelayMs = 0;
    quint16 m_papSlotCount = 0;
    float m_papRate = 0;
    QTimer * m_dmxStartTimer = nullptr;
    quint16 effectivePapSlotCount() const { return m_papSlotCount ? m_papSlotCount : m_slotCount; }
    // Keep-alive rate of the 0xDD stream (CStreamServer caps it at the maximum rate of the source)
    float papKeepAliveRate() const { return m_papRate > 0 ? m_papRate : E1_11::MIN_REFRESH_RATE_HZ; }
    void createPriorityUniverse();
    void writePriorityBuffer();
    // Unicast
    QHostAddress m_unicastAddress;
    // Protocol Version
    StreamingACNProtocolVersion m_version;
    // Timer to shutdown after timeout
    QTimer * m_checkTimeoutTimer;
    bool m_transmitTimeoutEnabled = true;
    // Synchronization Address
    quint16 m_synchronization;
    // Force_Synchronization option bit
    bool m_forceSync;
    // Secure password
    QString m_password;
    // Minimum and maximum send frequencies
    float m_minSendFreq;
    float m_maxSendFreq;
};

class CStreamServer : public QObject
{
    Q_OBJECT
public:

    /**
     * @brief getInstance returns the instance of CStreamServer.
     * @return Returns the one instance of the CStreamServer
     */
    static CStreamServer * getInstance();
    /**
     * @brief shutdown shuts down the CStreamServer.
     * not thread safe!
     */
    static void shutdown();

    //Use this to create a universe for a source cid, startcode, etc.
    //If it returns true, two parameters are filled in: The data buffer for the values that can
    //  be manipulated directly, and the handle to use when calling the rest of these functions.
    //Note that a universe number of 0 is invalid.
    //Set reserved to be 0 and options to either be 0 or PREVIEW_DATA_OPTION (can be changed later
    //  by OptionsPreviewData).
    //if ignore_inactivity_logic is set to false (the default for DMX), Tick will handle sending the
    //  3 identical packets at the lower frequency that sACN requires.  It sends these packets at
    //  send_intervalms intervals (again defaulted for DMX).  Note that even if you are not using the
    //  inactivity logic, send_intervalms expiry will trigger a resend of the current universe packet.
    //Data on this universe will not be initially sent until marked dirty.
    bool CreateUniverse(
        const CID & source_cid,
        const char * source_name,
        quint8 priority,
        quint16 synchronization,
        quint8 options,
        quint8 start_code,
        quint16 universe,
        quint16 slot_count,
        quint8 *& pslots,
        uint & handle,
        float minimum_send_rate = E1_11::MIN_REFRESH_RATE_HZ,
        float maximum_send_rate = E1_11::MAX_REFRESH_RATE_HZ,
        CIPAddr unicastAddress = CIPAddr(),
        StreamingACNProtocolVersion version = StreamingACNProtocolVersion::sACNProtocolRelease);

    //After you add data to the data buffer, call this to trigger the data send
    //on the next Tick boundary.
    //Otherwise, the data won't be sent until the inactivity or send_interval
    //time.
    //Due to the fact that access to the universes needs to be thread safe,
    //this function allows you to set an array of universes dirty at once
    //(to incur the lock overhead only once).  If your algorithm is to
    //SetUniversesDirty and then immediately call Tick, you will save a lock
    //access by passing these in directly to Tick.
    void SetUniverseDirty(uint handle);

    //Use this to destroy a universe.  While this is thread safe internal to the library,
    //this does invalidate the pslots array that CreateUniverse returned, so do not access
    //that memory after or during this call.  This function also handles the logic to
    //mark the stream as Terminated and send a few extra terminated packets.
    void DestroyUniverse(uint handle);

    //In the event that you want to send out a message for a particular
    //universe (and start code) in between ticks, call this function.
    //This is particularly useful if you want to ensure a priority change goes
    //out before a DMX value change.
    //This does not affect the dirty bit for the universe, inactivity count,
    //etc, and the tick will still operate normally when called.
    //This is not thread safe with Tick -- Don't call when Tick is called
    void SendUniverseNow(uint handle);

    void setUniverseName(uint handle, const char * name);
    void setUniversePriority(uint handle, quint8 priority);
    void setSynchronizationAddress(uint handle, quint16 address);
    // Removes a universe immediately, without sending Stream_Terminated packets.
    // Used to stop a per-address priority (0xDD) stream while the DMX stream of the same
    // source continues: Stream_Terminated would make receivers drop the whole source.
    // As with DestroyUniverse, the pslots buffer is invalid after this call.
    void RemoveUniverse(uint handle);
    // Fault injection (roadmap R4.2, R5.3): a suspended universe sends nothing, not even
    // keep-alives, and keeps its buffer, sequence and dirty state; resumed, a pending change is
    // sent at once. Destroying the universe ends the suspension (the Stream_Terminated packets go out).
    void setUniverseSuspended(uint handle, bool suspended);
    bool isUniverseSuspended(uint handle);
    // Keep-alive rate (Hz) of a universe, i.e. its minimum send rate; the maximum is unchanged
    void setKeepAliveRate(uint handle, float hz);
    // Writes to the data of a packet (levels, per-address priorities) under the transmit lock, so the
    // TickLoop never sends a packet with part of the old and part of the new values. edit runs only
    // if buffer (the data slots) still belongs to the universe: a stale buffer after a stop is
    // ignored. If edit returns true the universe is marked dirty and sent at once. edit must not
    // call CStreamServer (the lock is not recursive).
    void editUniverse(uint handle, const quint8 * buffer, const std::function<bool()> & edit);
    // Fault injection (roadmap R5.3): suspended for ms milliseconds, then resumed by the TickLoop
    // (a pending change goes out at once)
    void suspendFor(uint handle, int ms);
    // Fault injection (R5.2): 3 Stream_Terminated packets, then the universe goes on as before after
    // gapMs (suspended in between, same buffer and sequence). DestroyUniverse() cancels the resume.
    void terminateAndResume(uint handle, int gapMs);
    // Fault injection (R5.5): one-shot anomaly on the next packet(s) of the universe. The sequence
    // counter is shared by the 0x00 and 0xDD universes of a source (GetPSeq), so jumps, resets and
    // old numbers also show in the other stream.
    enum class SequenceFault
    {
        None,
        Drop, // the next value packets are not sent (lost), their sequence numbers are used
        Jump, // the next packet skips value sequence numbers
        Duplicate, // the next packet is sent twice with the same sequence number
        Old, // the next packet carries the expected sequence number minus value (1 = the last one sent)
        Reset // the sequence restarts from 0, as after a restart of the source
    };
    void injectSequenceFault(uint handle, SequenceFault fault, int value = 1);
    // Sets the Force_Synchronization option bit (E1.31-2018 6.2.6) of the universe.
    // The bit is actually sent only while the universe is synchronized (see applyForceSync).
    void setForceSynchronization(uint handle, bool force);
    void setSecurePassword(uint handle, const QString & password);

    // Set the minimum and maximum send frequency (FPS)
    void setSendFrequency(
        uint handle,
        float minimum = E1_11::MIN_REFRESH_RATE_HZ,
        float maximum = E1_11::MAX_REFRESH_RATE_HZ);

    //Use this to destroy a priority universe.
    void DEBUG_DESTROY_PRIORITY_UNIVERSE(uint handle);

    /*DEBUG USAGE ONLY --causes packets to be "dropped" on a particular universe*/
    void DEBUG_DROP_PACKET(uint handle, quint8 decrement);

    //sets the preview_data bit of the options field
    virtual void OptionsPreviewData(uint handle, bool preview);

    //sets the stream_terminated bit of the options field
    virtual void OptionsStreamTerminated(uint handle, bool terminated);

    // Fault injection on Universe Synchronization (roadmap R3, docs/fault-injection-sync.md).
    // Applies to every sync stream of the address, whatever the sources. Default: no fault.
    struct SyncFault
    {
        bool suspended = false; // R3.2: no sync packets, the data go on
        int everyN = 1; // R3.3: one sync every N ticks in which the group sends data
        float rateHz = 0; // R3.3: own rate (Hz), independent of the data; 0 = after the data
        int delayMs = 0; // R3.4: delay between the data of the group and its sync
        bool beforeData = false; // R3.5: sync sent before the data of the tick
        bool duplicate = false; // R3.5: every sync packet sent twice, same sequence number
        bool sourceCid = false; // R3.6: one stream per source, with the source CID

        bool isDefault() const
        {
            return !suspended && everyN == 1 && rateHz <= 0 && delayMs == 0 && !beforeData && !duplicate && !sourceCid;
        }
        bool operator==(const SyncFault & o) const
        {
            return suspended == o.suspended && everyN == o.everyN && rateHz == o.rateHz && delayMs == o.delayMs
                && beforeData == o.beforeData && duplicate == o.duplicate && sourceCid == o.sourceCid;
        }
    };
    void setSyncFault(quint16 syncAddress, const SyncFault & fault);
    SyncFault syncFault(quint16 syncAddress);
    std::map<quint16, SyncFault> syncFaults();
    void clearSyncFault(quint16 syncAddress); // also drops a pending skipSyncSequence()
    void clearSyncSkip(quint16 syncAddress); // only drops a pending skipSyncSequence()
    void clearSyncFaults();
    // R3.5: the next sync packet of every stream of the address jumps its sequence by count + 1
    void skipSyncSequence(quint16 syncAddress, quint8 count);
private slots:
    /**
   * @brief TickLoop - Handles transmission of sACN
   */
    void TickLoop();

private:

    CStreamServer();
    virtual ~CStreamServer();
    static CStreamServer * m_instance;

    sACNTxSocket * m_sendsock; //The actual socket used for sending
    QThread * m_thread;
    bool m_thread_stop;

    typedef std::pair<CID, quint16> cidanduniverse;
    //Each universe shares its sequence numbers across start codes.
    //This is the central storage location, along with a refcount
    typedef std::pair<int, quint8 *> seqref;
    std::map<cidanduniverse, seqref> m_seqmap;
    typedef std::map<cidanduniverse, seqref>::iterator seqiter;

    //Returns a pointer to the storage location for the universe, adding if need be.
    //The newly-added location contains sequence number 0.
    quint8 * GetPSeq(const CID & cid, quint16 universe);

    //Removes a reference to the storage location for the universe, removing completely if need be.
    void RemovePSeq(const CID & cid, quint16 universe);

    //Each universe is just the full buffer and some state
    struct universe
    {
        quint16 number; //The universe number
        quint8 start_code; //The start code
        uint handle; //The handle.  This is needed to help deletions.
        quint8 num_terminates; //The number of consecutive times the
        //stream_terminated option flag has been set.
        quint8 * psend; //The full sending buffer, which the user can access the data portion.
        //If NULL, this is not an active universe (just a hole in the vector)
        uint sendsize;
        bool isdirty;
        quint8
            num_suppress_remaining; //Packets left before we enter Transmission rate supression (E1.31:2016 6.6.2 (clause 1) logic)
        ttimer send_interval; //Whether or not it's time to send a non-dirty packet
        ttimer min_interval; //Whether it's too soon to send a packet
        QHostAddress sendaddr; //The multicast address we're sending to
        StreamingACNProtocolVersion version; //Draft or released sACN
        CID cid; // The CID
        PathwaySecure::password_t password; // Pathway Secure Protocol Password
        quint16 sync_address; // E1.31 Synchronization Address, NOT_SYNCHRONIZED_VALUE if unsynchronized
        bool force_sync; // Requested Force_Synchronization option bit
        bool suspended; // Fault injection: nothing sent while set (setUniverseSuspended)
        bool auto_resume; // suspendFor(): resumed when resume_timer expires
        ttimer resume_timer;
        int resume_after_terminate; // terminateAndResume(): gap in ms, -1 = none
        SequenceFault seq_fault; // injectSequenceFault()
        int seq_fault_value;

        //and the constructor
        universe()
            : number(0)
            , handle(0)
            , num_terminates(0)
            , psend(NULL)
            , isdirty(false)
            , num_suppress_remaining(0)
            , version(sACNProtocolRelease)
            , cid()
            , password("")
            , sync_address(NOT_SYNCHRONIZED_VALUE)
            , force_sync(false)
            , suspended(false)
            , auto_resume(false)
            , resume_after_terminate(-1)
            , seq_fault(SequenceFault::None)
            , seq_fault_value(0)
        {}
    };

    //The handle is the vector index
    std::vector<universe> m_multiverse;

    //Perform the logical destruction and cleanup of a universe
    //and its related objects.
    void DoDestruction(uint handle);

    // Writes the Force_Synchronization bit in the packet buffer: set only if requested and the
    // universe is synchronized (ratified E1.31, DMX start code, sync address != 0), cleared otherwise.
    // Called with m_writeMutex held.
    void applyForceSync(universe & u);

    // Universe Synchronization (E1.31-2018 section 11) senders.
    // A single stream per synchronization address and destination (multicast or unicast),
    // shared by all the sources synchronized to that address: synchronization applies to
    // universes, not to sources, so one packet per tick releases the whole group.
    // All the streams use m_syncCid, a CID dedicated to synchronization, so that the stream
    // identity never depends on which sources are currently transmitting.
    // Kept for the server lifetime so the sync sequence number never restarts.
    // With the SyncFault::sourceCid fault injection there is one stream per source CID instead
    // (third element: the source CID as a string, empty for the dedicated CID).
    typedef std::tuple<quint16, QString, QString> syncKey; // (sync address, unicast destination or empty for multicast, CID)
    std::map<syncKey, sACNSynchronizationTX *> m_syncSenders;
    const CID m_syncCid;
    // Sends one packet per key, applying the fault injection of each sync address
    void sendSynchronization(const std::set<syncKey> & keys, bool duplicateAllowed = true);
    // Keys (streams) of the universes currently synchronized to the address
    std::set<syncKey> syncKeysOf(quint16 syncAddress) const;
    syncKey syncKeyOf(const universe & u) const;

    // Fault injection on Universe Synchronization (roadmap R3), per sync address
    std::map<quint16, SyncFault> m_syncFaults;
    std::map<quint16, quint8> m_syncSkip; // one-shot sequence jumps
    std::map<quint16, unsigned int> m_syncFireCount; // for SyncFault::everyN
    // TickLoop pass 1 (sync groups): addresses due with their shortest minimum interval, universes
    // inside their interval with the time left, addresses waiting
    std::vector<std::pair<quint16, tock::resolution_t>> m_syncFiring;
    std::vector<std::pair<quint16, tock::resolution_t>> m_syncInside;
    std::vector<quint16> m_syncWaiting;
    std::map<quint16, ttimer> m_syncRateTimers; // for SyncFault::rateHz
    std::vector<std::pair<ttimer, syncKey>> m_delayedSync; // for SyncFault::delayMs (timer, stream)
    const SyncFault & syncFaultOf(quint16 syncAddress) const;

    // Mutex for write protection of members
    QMutex m_writeMutex;
};

#endif // SACNSENDER_H
