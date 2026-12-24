//
//  cprotocol.cpp
//  xlxd
//
//  Created by Jean-Luc Deltombe (LX3JL) on 01/11/2015.
//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.
//
// ----------------------------------------------------------------------------
//    This file is part of xlxd.
//
//    xlxd is free software: you can redistribute it and/or modify
//    it under the terms of the GNU General Public License as published by
//    the Free Software Foundation, either version 3 of the License, or
//    (at your option) any later version.
//
//    xlxd is distributed in the hope that it will be useful,
//    but WITHOUT ANY WARRANTY; without even the implied warranty of
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//    GNU General Public License for more details.
//
//    You should have received a copy of the GNU General Public License
//    along with Foobar.  If not, see <http://www.gnu.org/licenses/>.
// ----------------------------------------------------------------------------

#include "main.h"
#include "cprotocol.h"
#include "cclients.h"
#include "creflector.h"


////////////////////////////////////////////////////////////////////////////////////////
// constructor


CProtocol::CProtocol()
{
    m_bStopThread = false;
    m_pThread = NULL;
    m_Streams.reserve(NB_OF_MODULES);
}


////////////////////////////////////////////////////////////////////////////////////////
// destructor

CProtocol::~CProtocol()
{
    // kill threads
    m_bStopThread = true;
    if ( m_pThread != NULL )
    {
        m_pThread->join();
        delete m_pThread;
    }

    // empty queue
    m_Queue.Lock();
    while ( !m_Queue.empty() )
    {
        m_Queue.pop();
    }
    m_Queue.Unlock();
}

////////////////////////////////////////////////////////////////////////////////////////
// initialization

bool CProtocol::Init(void)
{
    // init reflector apparent callsign
    m_ReflectorCallsign = g_Reflector.GetCallsign();

    // reset stop flag
    m_bStopThread = false;

    // start  thread;
    m_pThread = new std::thread(CProtocol::Thread, this);

    // done
    return true;
}

void CProtocol::Close(void)
{
    m_bStopThread = true;
    if ( m_pThread != NULL )
    {
        m_pThread->join();
        delete m_pThread;
        m_pThread = NULL;
    }
}


////////////////////////////////////////////////////////////////////////////////////////
// thread

void CProtocol::Thread(CProtocol *This)
{
    while ( !This->m_bStopThread )
    {
        This->Task();
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// packet encoding helpers

bool CProtocol::EncodeDvPacket(const CPacket &packet, CBuffer *buffer) const
{
    bool ok = false;
    if ( packet.IsDvFrame() )
    {
        if ( packet.IsLastPacket() )
        {
            ok = EncodeDvLastFramePacket((const CDvLastFramePacket &)packet, buffer);
        }
        else
        {
            ok = EncodeDvFramePacket((const CDvFramePacket &)packet, buffer);
        }
    }
    else if ( packet.IsDvHeader() )
    {
        ok = EncodeDvHeaderPacket((const CDvHeaderPacket &)packet, buffer);
    }
    else
    {
        buffer->clear();
    }
    return ok;
}

////////////////////////////////////////////////////////////////////////////////////////
// streams helpers

void CProtocol::OnDvFramePacketIn(CDvFramePacket *Frame, const CIp *Ip)
{
    // find the stream
    CPacketStream *stream = GetStream(Frame->GetStreamId(), Ip);
    if ( stream == NULL )
    {
        // std::cout << "Deleting oprhaned Frame Packet with StreamId " << Frame->GetStreamId() << " from " << *Ip << std::endl;
        delete Frame;
    }
    else
    {
        //std::cout << "DV frame" << "from "  << *Ip << std::endl;
        // and push
        stream->Lock();
        stream->Push(Frame);
        stream->Unlock();
    }
}

void CProtocol::OnDvLastFramePacketIn(CDvLastFramePacket *Frame, const CIp *Ip)
{
    // find the stream
    CPacketStream *stream = GetStream(Frame->GetStreamId(), Ip);
    if ( stream == NULL )
    {
        // std::cout << "Deleting oprhaned Last Frame Packet with StreamId " << Frame->GetStreamId() << " from " << *Ip << std::endl;
        delete Frame;
    }
    else
    {
        // push
        stream->Lock();
        stream->Push(Frame);
        stream->Unlock();

        FinishStream(stream);
    }
}

// Drop every cached reference before the module can be reopened by another
// protocol. Only this protocol's task thread mutates its stream cache.
void CProtocol::FinishStream(CPacketStream *stream)
{
    for (auto it = m_Streams.begin(); it != m_Streams.end(); ) {
        if (*it == stream) it = m_Streams.erase(it);
        else ++it;
    }
    bool empty;
    do {
        stream->Lock();
        empty = stream->empty();
        stream->Unlock();
        if (!empty) CTimePoint::TaskSleepFor(10);
    } while (!empty);
    HandleQueue();
    g_Reflector.CloseStream(stream);
}

CPacketStream *CProtocol::GetStream(uint16 uiStreamId, const CIp *Ip)
{
    if (!Ip || !uiStreamId) return NULL;
    for (auto *candidate : m_Streams) {
        candidate->Lock();
        const CIp *owner = candidate->GetOwnerIp();
        const bool match = candidate->IsOpen() &&
            candidate->GetStreamId() == uiStreamId && owner && *Ip == *owner;
        candidate->Unlock();
        if (match) return candidate;
    }
    return NULL;
}

void CProtocol::CheckStreamsTimeout(void)
{
    // Erasing must not skip the next entry when adjacent streams expire.
    size_t i = 0;
    while (i < m_Streams.size()) {
        auto *stream = m_Streams[i];
        stream->Lock();
        const bool expired = stream->IsExpired();
        if (!expired) { stream->Unlock(); ++i; continue; }
#ifdef XLXD_SOFTWARE_AMBE
        // End local DExtra/MMDVM streams explicitly on lost terminators.
        // Do not synthesize XLX-peer or other protocol-specific endings.
        auto *owner = stream->GetOwnerClient();
        if (stream->IsOpen() && owner &&
            (owner->GetProtocol() == PROTOCOL_DEXTRA ||
             owner->GetProtocol() == PROTOCOL_DMRMMDVM)) {
            dstar_dvframe empty = {};
            stream->Push(new CDvLastFramePacket(&empty, stream->GetStreamId(), 0xFF));
            stream->Unlock();
            FinishStream(stream);
            continue;
        }
#endif
        stream->Unlock();
        m_Streams.erase(m_Streams.begin()+i);
        g_Reflector.CloseStream(stream);
    }
}

////////////////////////////////////////////////////////////////////////////////////////
// queue helper

void CProtocol::HandleQueue(void)
{
    // the default protocol just keep queue empty
    m_Queue.Lock();
    while ( !m_Queue.empty() )
    {
        delete m_Queue.front();
        m_Queue.pop();
    }
    m_Queue.Unlock();
}

////////////////////////////////////////////////////////////////////////////////////////
// syntax helper

bool CProtocol::IsNumber(char c) const
{
    return ((c >= '0') && (c <= '9'));
}

bool CProtocol::IsLetter(char c) const
{
    return ((c >= 'A') && (c <= 'Z'));
}

bool CProtocol::IsSpace(char c) const
{
    return (c == ' ');
}

////////////////////////////////////////////////////////////////////////////////////////
// DestId to Module helper

char CProtocol::DmrDstIdToModule(uint32 tg) const
{
    return ((char)((tg % 26)-1) + 'A');
}

uint32 CProtocol::ModuleToDmrDestId(char m) const
{
    return (uint32)(m - 'A')+1;
}

