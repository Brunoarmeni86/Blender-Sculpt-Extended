// SPDX-License-Identifier: GPL-2.0-or-later
// Windows x64 process VA census. Read-only; no process injection or memory reads.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace PP10 {
    public static class VmProbe {
        const uint Commit=0x1000, Reserve=0x2000, Release=0x8000;
        const uint Private=0x20000, Mapped=0x40000, Image=0x1000000;
        [StructLayout(LayoutKind.Sequential)]
        struct Mbi64 {
            public ulong BaseAddress, AllocationBase;
            public uint AllocationProtect, Alignment1;
            public ulong RegionSize;
            public uint State, Protect, Type, Alignment2;
        }
        [StructLayout(LayoutKind.Sequential)]
        struct SystemInfo {
            public uint Architecture, PageSize;
            public IntPtr MinimumAddress, MaximumAddress;
            public UIntPtr ActiveProcessorMask;
            public uint NumberOfProcessors, ProcessorType, AllocationGranularity;
            public ushort ProcessorLevel, ProcessorRevision;
        }
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern UIntPtr VirtualQueryEx(IntPtr process, IntPtr address, out Mbi64 buffer, UIntPtr length);
        [DllImport("kernel32.dll")]
        static extern void GetSystemInfo(out SystemInfo info);
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern IntPtr VirtualAlloc(IntPtr address, UIntPtr size, uint type, uint protect);
        [DllImport("kernel32.dll", SetLastError=true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        static extern bool VirtualFree(IntPtr address, UIntPtr size, uint type);

        public sealed class RegionGroup {
            public string allocation_base { get; set; }
            public ulong committed_private_bytes { get; set; }
            public ulong reserved_bytes { get; set; }
            public ulong region_count { get; set; }
        }
        public sealed class Census {
            public bool complete { get; set; }
            public int win32_error { get; set; }
            public ulong committed_private_bytes { get; set; }
            public ulong committed_mapped_bytes { get; set; }
            public ulong committed_image_bytes { get; set; }
            public ulong committed_other_bytes { get; set; }
            public ulong reserved_bytes { get; set; }
            public ulong region_count { get; set; }
            public ulong watched_private_bytes { get; set; }
            public ulong watched_reserved_bytes { get; set; }
            public List<RegionGroup> largest_private_groups { get; set; }
        }
        public static Census Capture(IntPtr process, ulong watchBase) {
            if(IntPtr.Size!=8 || Marshal.SizeOf(typeof(Mbi64))!=48)
                throw new PlatformNotSupportedException("PP10 VM census requires 64-bit Windows PowerShell");
            SystemInfo si; GetSystemInfo(out si);
            ulong cursor=(ulong)si.MinimumAddress.ToInt64(), max=(ulong)si.MaximumAddress.ToInt64();
            var result=new Census();
            var groups=new Dictionary<ulong,RegionGroup>();
            while(cursor<=max) {
                Mbi64 r;
                if(VirtualQueryEx(process,new IntPtr((long)cursor),out r,new UIntPtr(48u)).ToUInt64()!=48) {
                    result.win32_error=Marshal.GetLastWin32Error();
                    break;
                }
                ulong next=r.BaseAddress+r.RegionSize;
                if(next<=cursor || r.RegionSize==0) throw new InvalidOperationException("Nonprogressing VirtualQueryEx");
                ++result.region_count;
                if(r.State==Commit) {
                    switch(r.Type) {
                        case Private: result.committed_private_bytes+=r.RegionSize; break;
                        case Mapped: result.committed_mapped_bytes+=r.RegionSize; break;
                        case Image: result.committed_image_bytes+=r.RegionSize; break;
                        default: result.committed_other_bytes+=r.RegionSize; break;
                    }
                } else if(r.State==Reserve) result.reserved_bytes+=r.RegionSize;
                if(r.AllocationBase!=0 && ((r.State==Commit && r.Type==Private) || r.State==Reserve)) {
                    RegionGroup group;
                    if(!groups.TryGetValue(r.AllocationBase,out group)) {
                        group=new RegionGroup {allocation_base=r.AllocationBase.ToString("X16")};
                        groups.Add(r.AllocationBase,group);
                    }
                    ++group.region_count;
                    if(r.State==Commit) group.committed_private_bytes+=r.RegionSize;
                    else group.reserved_bytes+=r.RegionSize;
                    if(r.AllocationBase==watchBase) {
                        if(r.State==Commit) result.watched_private_bytes+=r.RegionSize;
                        else result.watched_reserved_bytes+=r.RegionSize;
                    }
                }
                cursor=next;
            }
            result.complete=cursor>max;
            var sorted=new List<RegionGroup>();
            foreach(var group in groups.Values) if(group.committed_private_bytes>0) sorted.Add(group);
            sorted.Sort(delegate(RegionGroup a,RegionGroup b) {
                int cmp=b.committed_private_bytes.CompareTo(a.committed_private_bytes);
                return cmp!=0?cmp:String.CompareOrdinal(a.allocation_base,b.allocation_base);
            });
            if(sorted.Count>12) sorted.RemoveRange(12,sorted.Count-12);
            result.largest_private_groups=sorted;
            return result;
        }
        // Controlled synthetic allocation proves that reserve and commit are
        // distinguished and that the x64 structure layout is correct.
        public static void SelfTest() {
            const uint reserveSize=8u*1024*1024, commitSize=2u*1024*1024;
            IntPtr address=VirtualAlloc(IntPtr.Zero,new UIntPtr(reserveSize),Reserve,0x04);
            if(address==IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
            try {
                if(VirtualAlloc(address,new UIntPtr(commitSize),Commit,0x04)!=address)
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                using(var p=Process.GetCurrentProcess()) {
                    Census c=Capture(p.Handle,(ulong)address.ToInt64());
                    if(!c.complete || c.watched_private_bytes!=commitSize || c.watched_reserved_bytes!=reserveSize-commitSize)
                        throw new InvalidOperationException("PP10 VM census self-test mismatch");
                }
            } finally { if(!VirtualFree(address,UIntPtr.Zero,Release)) throw new Win32Exception(Marshal.GetLastWin32Error()); }
        }
    }
}
