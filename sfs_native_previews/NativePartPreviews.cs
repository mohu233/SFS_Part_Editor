using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using ModLoader;
using Newtonsoft.Json;
using SFS.Builds;
using SFS.Parts;
using SFS.Parts.Modules;
using SFS.UI;
using UnityEngine;
using Object = UnityEngine.Object;

namespace SfsNativePreviews
{
    public sealed class NativePartPreviews : Mod
    {
        public override string ModNameID { get { return "sfs_native_previews"; } }
        public override string DisplayName { get { return "Native Part Previews"; } }
        public override string Author { get { return "SFS Texture Editor"; } }
        public override string MinimumGameVersionNecessary { get { return "1.6.00.16"; } }
        public override string ModVersion { get { return "1.0.0"; } }
        public override string Description { get { return "Offers the game's part picker previews to the local blueprint editor on request."; } }

        public override void Load()
        {
            var owner = new GameObject("Native Part Previews");
            Object.DontDestroyOnLoad(owner);
            owner.AddComponent<PreviewWorker>();
        }
    }

    public sealed class PreviewWorker : MonoBehaviour
    {
        private const int MaxPreviewBytes = 16 * 1024 * 1024;
        private PreviewServer server;
        private Queue<VariantRef> remaining;
        private int capturedBytes;
        private int total;
        private float nextLookup;
        private PickGridUI picker;

        private void Awake()
        {
            server = new PreviewServer(Application.version);
            if (!server.Start())
            {
                Debug.LogWarning("Native Part Previews: the local port is unavailable.");
                enabled = false;
            }
        }

        private void Update()
        {
            if (!server.Requested || !PartIconCreator.main) return;
            if (!picker)
            {
                if (Time.unscaledTime < nextLookup) return;
                nextLookup = Time.unscaledTime + .3f;
                picker = Object.FindAnyObjectByType<PickGridUI>();
                if (!picker) return;
            }
            if (remaining == null)
            {
                if (!SFS.Base.partsLoader || SFS.Base.partsLoader.partVariants == null) return;
                BeginCollection();
            }
            if (remaining.Count == 0) return;

            // Use the game's camera once per frame so loading does not monopolize the build screen.
            var variant = remaining.Dequeue();
            Capture(variant);
            server.CollectionProgress(total - remaining.Count, remaining.Count == 0);
        }

        private void BeginCollection()
        {
            remaining = new Queue<VariantRef>();
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var variant in SFS.Base.partsLoader.partVariants.Values)
            {
                if (!variant.part || !seen.Add(Key(variant))) continue;
                foreach (var tag in variant.GetPickTags())
                {
                    if (!tag.tag) continue;
                    remaining.Enqueue(variant);
                    break;
                }
            }
            total = remaining.Count;
            server.StartCollection(total);
        }

        private static string Key(VariantRef variant)
        {
            return variant.part.name + ":" + variant.variantIndex_A.ToString(CultureInfo.InvariantCulture)
                + ":" + variant.variantIndex_B.ToString(CultureInfo.InvariantCulture);
        }

        private void Capture(VariantRef variant)
        {
            Part part = null;
            RenderTexture texture = null;
            Texture2D pixels = null;
            var previousTexture = RenderTexture.active;
            try
            {
                part = PartsLoader.CreatePart(variant, true);
                if (!part || part.GetOwnershipState() != OwnershipState.OwnedAndUnlocked
                    || (SFS.Career.CareerState.main != null && !SFS.Career.CareerState.main.HasPart(variant))) return;
                part.gameObject.SetActive(true);
                Vector2 pickerAspect;
                texture = PartIconCreator.main.CreatePartIcon_PickGrid(part, out pickerAspect);
                if (!texture) return;
                pixels = ImageTools.RenderTextureTo2D(texture, texture.width, texture.height);
                var png = ImageConversion.EncodeToPNG(pixels);
                if (png == null || png.Length == 0 || png.Length > MaxPreviewBytes - capturedBytes) return;
                capturedBytes += png.Length;
                server.Put(Key(variant), "data:image/png;base64," + Convert.ToBase64String(png));
            }
            catch (Exception error)
            {
                Debug.LogWarning("Native Part Previews: " + Key(variant) + ": " + error.Message);
            }
            finally
            {
                RenderTexture.active = previousTexture;
                if (pixels) Object.Destroy(pixels);
                if (texture)
                {
                    texture.Release();
                    Object.Destroy(texture);
                }
                if (part)
                {
                    part.gameObject.SetActive(false);
                    Object.Destroy(part.gameObject);
                }
            }
        }

        private void OnDestroy()
        {
            if (server != null) server.Stop();
        }
    }

    internal sealed class PreviewServer
    {
        private const int Port = 18485;
        private const string Route = "/v1/previews";
        private const string HostHeader = "Host: 127.0.0.1:18485";
        private readonly object gate = new object();
        private readonly string version;
        private readonly Dictionary<string, string> parts = new Dictionary<string, string>(StringComparer.Ordinal);
        private volatile bool requested;
        private volatile bool running;
        private TcpListener listener;
        private string state = "waiting-build";
        private int total;
        private int completed;

        public PreviewServer(string version)
        {
            this.version = version;
        }

        public bool Requested { get { return requested; } }

        public bool Start()
        {
            listener = new TcpListener(IPAddress.Loopback, Port);
            try { listener.Start(8); }
            catch (SocketException) { return false; }
            running = true;
            var worker = new Thread(Serve) { IsBackground = true, Name = "SFS native previews" };
            worker.Start();
            return true;
        }

        public void Stop()
        {
            running = false;
            if (listener != null) listener.Stop();
        }

        public void StartCollection(int count)
        {
            lock (gate)
            {
                total = count;
                state = count == 0 ? "ready" : "collecting";
            }
        }

        public void Put(string key, string image)
        {
            lock (gate) parts[key] = image;
        }

        public void CollectionProgress(int count, bool complete)
        {
            lock (gate)
            {
                completed = count;
                if (complete) state = "ready";
            }
        }

        private byte[] Snapshot()
        {
            string progress;
            int expected, processed;
            Dictionary<string, string> contents;
            lock (gate)
            {
                progress = state;
                expected = total;
                processed = completed;
                contents = new Dictionary<string, string>(parts, StringComparer.Ordinal);
            }
            return Encoding.UTF8.GetBytes(JsonConvert.SerializeObject(new
            {
                schema = 1, version, state = progress, total = expected, completed = processed, parts = contents
            }));
        }

        private void Serve()
        {
            while (running)
            {
                try
                {
                    using (var client = listener.AcceptTcpClient())
                    using (var stream = client.GetStream())
                    {
                        stream.ReadTimeout = 1600;
                        stream.WriteTimeout = 5000;
                        var header = ReadHeader(stream);
                        if (header == null) continue;
                        var lines = header.Split(new[] { "\r\n" }, StringSplitOptions.None);
                        if (lines[0] != "GET " + Route + " HTTP/1.1")
                        {
                            Respond(stream, "404 Not Found", Encoding.UTF8.GetBytes("{}"));
                            continue;
                        }
                        var localOrigin = Array.Exists(lines, line => string.Equals(line.Trim(), HostHeader,
                            StringComparison.OrdinalIgnoreCase));
                        if (!localOrigin)
                        {
                            Respond(stream, "403 Forbidden", Encoding.UTF8.GetBytes("{}"));
                            continue;
                        }
                        requested = true;
                        Respond(stream, "200 OK", Snapshot());
                    }
                }
                catch (IOException) { }
                catch (SocketException) { }
                catch (ObjectDisposedException) { if (!running) return; }
            }
        }

        private static string ReadHeader(Stream stream)
        {
            const int limit = 8192;
            var header = new StringBuilder();
            for (var index = 0; index < limit; index++)
            {
                var next = stream.ReadByte();
                if (next < 0) return null;
                header.Append((char)next);
                var size = header.Length;
                if (size >= 4 && header[size - 4] == '\r' && header[size - 3] == '\n'
                    && header[size - 2] == '\r' && header[size - 1] == '\n') return header.ToString();
            }
            return null;
        }

        private static void Respond(Stream stream, string result, byte[] body)
        {
            var header = Encoding.ASCII.GetBytes("HTTP/1.1 " + result
                + "\r\nContent-Type: application/json; charset=utf-8\r\nCache-Control: no-store"
                + "\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\nContent-Length: "
                + body.Length.ToString(CultureInfo.InvariantCulture) + "\r\n\r\n");
            stream.Write(header, 0, header.Length);
            stream.Write(body, 0, body.Length);
        }
    }
}
