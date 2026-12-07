/* The read-only File Transfer server and the catalogue it serves (issue #35).
 *
 * Seam: the payload manager core. FTP requests in as FILE_TRANSFER_PROTOCOL
 * frames, replies out through the same emit set every suite reads. The point
 * a Client reads off the wire: a FILE_TRANSFER_PROTOCOL frame now gets an
 * answer — an FTP burst is not silence — and the bytes it downloads for the
 * catalogue are this build row's document, so PAYLOAD_CATALOGUE_STATUS can
 * point at it (state AVAILABLE, revision 1, the document's CRC) and echo the
 * correlation key from parameters 4 and 5 of the request it answers.
 *
 * The law: https://mavlink.io/en/services/ftp.html for the framing — the
 * 251-byte payload opens with seq, session, opcode, size, req_opcode,
 * burst_complete, padding, offset — and for the read-side opcodes this
 * server answers; deps/mavlink-military/docs/en/services/payload_metadata.md
 * for the exchange that points at the file; military.xml's
 * PAYLOAD_CATALOGUE_STATUS for the correlation key and the catalogue CRC32
 * (reflected 0xEDB88320, initial 0, no final XOR — check value 0x2DFD2D88,
 * pinned below so a silent polynomial swap cannot pass).
 *
 * A Client that never talks FTP must see no behaviour change: this suite
 * counts FILE_TRANSFER_PROTOCOL frames in every non-FTP exchange and finds
 * none, and the pre-existing suites pass with only the two
 * UNAVAILABLE-to-AVAILABLE expectations moved.
 */
#include "pm_test_helpers.h"

#define FTP_PATH_CATALOGUE "mftp:///payload_catalogue.json"
#define FTP_PATH_METADATA "mftp:///COMPONENT.metadata"
#define FTP_PATH_EVENTS "mftp:///EVENTS.metadata"
#define FTP_CHUNK 239 /* the FTP data field's maximum */

static void pm_setup_bomb(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* ---- FTP frames in, FTP replies out ---- */

static void inject_ftp(uint8_t seq, uint8_t opcode, uint8_t session,
                       uint32_t offset, uint8_t size, const uint8_t *data,
                       uint64_t now_usec, struct pm_emit *out)
{
    uint8_t payload[MAVLINK_MSG_FILE_TRANSFER_PROTOCOL_FIELD_PAYLOAD_LEN];
    memset(payload, 0, sizeof(payload));
    payload[0] = (uint8_t)(seq & 0xff);
    payload[1] = (uint8_t)(seq >> 8);
    payload[2] = session;
    payload[3] = opcode;
    payload[4] = size;
    payload[8] = (uint8_t)(offset & 0xff);
    payload[9] = (uint8_t)((offset >> 8) & 0xff);
    payload[10] = (uint8_t)((offset >> 16) & 0xff);
    payload[11] = (uint8_t)((offset >> 24) & 0xff);
    if (size != 0 && data != NULL) {
        memcpy(payload + 12, data, size);
    }
    mavlink_message_t msg;
    mavlink_msg_file_transfer_protocol_pack(TEST_REQ_SYSTEM_ID,
                                            TEST_REQ_COMPONENT_ID, &msg, 0,
                                            pm.cfg->system_id,
                                            pm.cfg->component_id, payload);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_ftp_path(uint8_t seq, uint8_t opcode, const char *path,
                            uint64_t now_usec, struct pm_emit *out)
{
    inject_ftp(seq, opcode, 0, 0, (uint8_t)strlen(path),
               (const uint8_t *)path, now_usec, out);
}

/* First FILE_TRANSFER_PROTOCOL frame of an emit set, decoded. */
static bool ftp_reply(const struct pm_emit *out,
                      mavlink_file_transfer_protocol_t *r)
{
    const mavlink_message_t *m =
        emit_first(out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL);
    if (m == NULL) {
        return false;
    }
    mavlink_msg_file_transfer_protocol_decode(m, r);
    return true;
}

static uint32_t ftp_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* Open the catalogue and burst it whole into doc; returns the byte count.
 * The burst starts at 0 and the document fits one burst on every row. */
static uint16_t burst_catalogue(char *doc, uint64_t now_usec)
{
    struct pm_emit out;
    inject_ftp_path(100, MAV_FTP_OPCODE_OPENFILERO, FTP_PATH_CATALOGUE,
                    now_usec, &out);
    mavlink_file_transfer_protocol_t r;
    if (!ftp_reply(&out, &r) || r.payload[3] != MAV_FTP_OPCODE_ACK) {
        return 0;
    }
    uint8_t session = r.payload[2];
    inject_ftp(101, MAV_FTP_OPCODE_BURSTREADFILE, session, 0, FTP_CHUNK, NULL,
               now_usec + 10000ULL, &out);
    uint16_t got = 0;
    bool first = true;
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) {
            continue;
        }
        mavlink_file_transfer_protocol_t f;
        mavlink_msg_file_transfer_protocol_decode(&out.msgs[i], &f);
        if (first) {
            first = false; /* the burst's own ACK: the burst length */
            continue;
        }
        if (got + f.payload[4] > PM_CATALOGUE_BYTES) {
            break;
        }
        memcpy(doc + got, f.payload + 12, f.payload[4]);
        got += f.payload[4];
        if (f.payload[6] == 1) {
            break; /* burst_complete */
        }
    }
    doc[got] = '\0';
    return got;
}

/* The document is whole JSON without a parser: braces and brackets balance
 * outside the strings, and the strings close. */
static bool json_balanced(const char *s)
{
    int depth = 0;
    bool in_str = false;
    for (; *s != '\0'; s++) {
        if (in_str) {
            if (*s == '"') {
                in_str = false;
            }
            continue;
        }
        if (*s == '"') {
            in_str = true;
        } else if (*s == '{' || *s == '[') {
            depth++;
        } else if (*s == '}' || *s == ']') {
            depth--;
            if (depth < 0) {
                return false;
            }
        }
    }
    return depth == 0 && !in_str;
}

/* The comma a JSON object needs between members, which json_balanced cannot
 * see: the entry builder once emitted "functionType" straight into "label",
 * valid-looking balance and all. Every "label" member in a catalogue
 * document follows another member, so every one must be comma-separated. */
static bool commas_separate_fields(const char *s)
{
    static const char needle[] = "\"label\"";
    const char *p = s;
    while ((p = strstr(p, needle)) != NULL) {
        if (p == s || p[-1] != ',') {
            return false;
        }
        p += sizeof(needle) - 1;
    }
    return true;
}

/* MAVLink CRC32, copied into the test so the firmware's field and the
 * bytes on the wire are checked against a second implementation. */
static uint32_t crc32_local(const uint8_t *bytes, uint16_t len)
{
    uint32_t crc = 0;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= bytes[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

/* A REQUEST_MESSAGE for the catalogue status with the correlation key in
 * command parameters 4 and 5. */
static void inject_request_catalogue(float p4, float p5, uint64_t now_usec,
                                     struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                                  &msg, pm.cfg->system_id,
                                  pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                                  0.0f, 0.0f, p4, p5, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void decode_status(const struct pm_emit *out,
                          mavlink_payload_catalogue_status_t *cs)
{
    mavlink_msg_payload_catalogue_status_decode(
        emit_first(out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS), cs);
}

static uint8_t ack_result(const struct pm_emit *out)
{
    const mavlink_message_t *m = emit_first(out, MAVLINK_MSG_ID_COMMAND_ACK);
    if (m == NULL) {
        return 255;
    }
    mavlink_command_ack_t ack;
    mavlink_msg_command_ack_decode(m, &ack);
    return ack.result;
}

/* ---- The read path: open, burst, read, EOF, terminate ---- */
static void test_ftp_open_burst_read_and_terminate(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    /* An FTP burst gets answers now: opening the catalogue answers with the
     * session and the file size (issue #35: msgid 110 used to be silence). */
    inject_ftp_path(1, MAV_FTP_OPCODE_OPENFILERO, FTP_PATH_CATALOGUE,
                    1000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 1);
    mavlink_file_transfer_protocol_t r;
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[5] == MAV_FTP_OPCODE_OPENFILERO);
    CHECK(r.payload[0] == 1 && r.payload[1] == 0); /* the request's seq */
    uint8_t session = r.payload[2];
    CHECK(session != 0);
    CHECK(r.payload[4] == 4);
    CHECK(ftp_le32(r.payload + 12) == pm.catalogue_len);

    /* The burst answers with its own ACK, then chunks; the last chunk says
     * burst_complete and the whole concatenates to the served document.
     * Issue #36's profile listing grew the bomb document past one more
     * chunk boundary, so the burst was five frames where it was four, and
     * issue #33's event listing grew it past the next one: six frames now,
     * another size fact and no protocol change. */
    inject_ftp(2, MAV_FTP_OPCODE_BURSTREADFILE, session, 0, FTP_CHUNK, NULL,
               1010000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 6);
    char doc[PM_CATALOGUE_BYTES];
    uint16_t got = 0;
    bool saw_ack = false;
    bool saw_complete = false;
    bool complete_only_on_last = true;
    bool first = true;
    for (uint8_t i = 0; i < out.count && !saw_complete; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) {
            continue;
        }
        mavlink_file_transfer_protocol_t f;
        mavlink_msg_file_transfer_protocol_decode(&out.msgs[i], &f);
        if (first) {
            first = false;
            saw_ack = (f.payload[3] == MAV_FTP_OPCODE_ACK &&
                       f.payload[5] == MAV_FTP_OPCODE_BURSTREADFILE &&
                       f.payload[4] == 4 &&
                       ftp_le32(f.payload + 12) == pm.catalogue_len);
            continue;
        }
        CHECK(f.payload[3] == MAV_FTP_OPCODE_BURSTREADFILE);
        CHECK(f.payload[6] == (uint8_t)((got + f.payload[4] ==
                                         pm.catalogue_len)
                                            ? 1
                                            : 0));
        if (f.payload[6] == 1 && got + f.payload[4] != pm.catalogue_len) {
            complete_only_on_last = false;
        }
        memcpy(doc + got, f.payload + 12, f.payload[4]);
        got += f.payload[4];
        if (f.payload[6] == 1) {
            saw_complete = true;
        }
    }
    CHECK(saw_ack);
    CHECK(saw_complete);
    CHECK(complete_only_on_last);
    CHECK(got == pm.catalogue_len);
    CHECK(memcmp(doc, pm.catalogue_bytes, got) == 0);

    /* ReadFile at an offset returns exactly those bytes. */
    inject_ftp(3, MAV_FTP_OPCODE_READFILE, session, 0, 5, NULL, 1020000ULL,
               &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[4] == 5);
    CHECK(memcmp(r.payload + 12, pm.catalogue_bytes, 5) == 0);

    /* A read at the end of the file is the NAK EOF the download ends on. */
    inject_ftp(4, MAV_FTP_OPCODE_READFILE, session, pm.catalogue_len,
               FTP_CHUNK, NULL, 1030000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_NAK);
    CHECK(r.payload[4] == 1);
    CHECK(r.payload[12] == MAV_FTP_ERR_EOF);

    /* TerminateSession closes it; a read on the closed session is refused. */
    inject_ftp(5, MAV_FTP_OPCODE_TERMINATESESSION, session, 0, 0, NULL,
               1040000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    inject_ftp(6, MAV_FTP_OPCODE_READFILE, session, 0, FTP_CHUNK, NULL,
               1050000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_NAK);
    CHECK(r.payload[12] == MAV_FTP_ERR_INVALIDSESSION);
}

/* ---- The document names this row, whichever row the build carries ---- */
static void test_catalogue_document_names_the_build_row(void)
{
    char doc[PM_CATALOGUE_BYTES];
    pm_setup_bomb();
    uint16_t bomb_len = burst_catalogue(doc, 2000000ULL);
    uint32_t bomb_crc = pm.catalogue_crc32;
    CHECK(bomb_len == pm.catalogue_len);
    CHECK(bomb_len + 128 <= PM_CATALOGUE_BYTES); /* headroom on this row */
    CHECK(doc[0] == '{');
    CHECK(doc[bomb_len - 1] == '}');
    CHECK(json_balanced(doc));
    CHECK(commas_separate_fields(doc));
    CHECK(strstr(doc, "\"payloadId\":11") != NULL);
    CHECK(strstr(doc, "\"label\":\"bomb\"") != NULL);
    CHECK(strstr(doc, "com.teensy-mavlink.command-detonate") != NULL);
    CHECK(strstr(doc, "com.teensy-mavlink.proximity") != NULL);
    CHECK(strstr(doc, "\"inhibitId\":3") != NULL);
    CHECK(strstr(doc, "\"measurementId\":1") != NULL);

    /* The dropper row generates its own document: three Functions, standard
     * types so no private keys, and a different payload id and CRC. */
    payload_manager_init(&pm, &pm_config_dropper);
    uint16_t drop_len = burst_catalogue(doc, 3000000ULL);
    CHECK(drop_len == pm.catalogue_len);
    CHECK(pm.catalogue_crc32 != bomb_crc);
    CHECK(json_balanced(doc));
    CHECK(commas_separate_fields(doc));
    CHECK(strstr(doc, "\"payloadId\":12") != NULL);
    CHECK(strstr(doc, "\"label\":\"release\"") != NULL);
    CHECK(strstr(doc, "\"label\":\"marker-light\"") != NULL);
    CHECK(strstr(doc, "\"label\":\"grapple\"") != NULL);
    CHECK(strstr(doc, "privateTypeKey") == NULL);
}

/* ---- PAYLOAD_CATALOGUE_STATUS points at the document ---- */
static void test_catalogue_status_points_at_the_document(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    inject_request_catalogue(0.0f, 0.0f, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 1);
    mavlink_payload_catalogue_status_t cs;
    decode_status(&out, &cs);
    CHECK(cs.catalogue_state == PAYLOAD_CATALOGUE_STATE_AVAILABLE);
    CHECK(cs.catalogue_revision == 1);
    CHECK(cs.catalogue_file_crc == pm.catalogue_crc32);
    CHECK(cs.catalogue_file_crc == crc32_local(pm.catalogue_bytes,
                                               pm.catalogue_len));
    /* No key asked, no key answered — and the definition manifest digest
     * stays unfilled (all zero): that is still not served. */
    CHECK(cs.request_id == 0);
    CHECK(cs.session_id == 0);
    bool digest_unfilled = true;
    for (int i = 0;
         i < MAVLINK_MSG_PAYLOAD_CATALOGUE_STATUS_FIELD_DEFINITION_MANIFEST_SHA256_LEN;
         i++) {
        if (cs.definition_manifest_sha256[i] != 0) {
            digest_unfilled = false;
        }
    }
    CHECK(digest_unfilled);
}

static void test_catalogue_status_echoes_the_correlation_key(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    /* The key from parameters 4 and 5 rides the reply unchanged. */
    inject_request_catalogue(7.0f, 9.0f, 2000000ULL, &out);
    mavlink_payload_catalogue_status_t cs;
    decode_status(&out, &cs);
    CHECK(cs.request_id == 7);
    CHECK(cs.session_id == 9);
    CHECK(cs.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(cs.requester_component_id == TEST_REQ_COMPONENT_ID);

    /* The key belongs to one status: the next report, this one the startup
     * announcement, carries 0 again. */
    payload_manager_announce_startup(&pm, 3000000ULL, &out);
    decode_status(&out, &cs);
    CHECK(cs.request_id == 0);
    CHECK(cs.session_id == 0);

    /* The top of the range is answered; above it and a fraction are DENIED
     * and send no status. */
    inject_request_catalogue(16777215.0f, 1.0f, 4000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    decode_status(&out, &cs);
    CHECK(cs.request_id == 16777215);
    CHECK(cs.session_id == 1);

    inject_request_catalogue(16777216.0f, 0.0f, 5000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_DENIED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 0);

    inject_request_catalogue(1.5f, 0.0f, 6000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_DENIED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 0);

    /* NaN reads as 0, the dialect's reading for an unused parameter. */
    inject_request_catalogue(NAN_PARAM, NAN_PARAM, 7000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    decode_status(&out, &cs);
    CHECK(cs.request_id == 0);
    CHECK(cs.session_id == 0);
}

/* ---- The component-metadata exchange names the file ---- */
static void test_component_metadata_names_the_general_file(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    inject_command_long(MAV_CMD_REQUEST_MESSAGE,
                        MAVLINK_MSG_ID_COMPONENT_METADATA, 0.0f, 0.0f,
                        2000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMPONENT_METADATA) == 1);
    const mavlink_message_t *m =
        emit_first(&out, MAVLINK_MSG_ID_COMPONENT_METADATA);
    CHECK(m != NULL);
    if (m == NULL) {
        return;
    }
    mavlink_component_metadata_t md;
    mavlink_msg_component_metadata_decode(m, &md);
    CHECK(strncmp(md.uri, FTP_PATH_METADATA, strlen(FTP_PATH_METADATA)) == 0);
    CHECK(md.file_crc == pm.metadata_crc32);

    /* The general file itself comes over FTP and lists the catalogue with
     * its URI: the exchange ends where the catalogue download begins. */
    inject_ftp_path(20, MAV_FTP_OPCODE_OPENFILERO, FTP_PATH_METADATA,
                    2100000ULL, &out);
    mavlink_file_transfer_protocol_t r;
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    uint8_t session = r.payload[2];
    CHECK(ftp_le32(r.payload + 12) == pm.metadata_len);
    inject_ftp(21, MAV_FTP_OPCODE_READFILE, session, 0, pm.metadata_len, NULL,
               2110000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[4] == pm.metadata_len);
    char gen[PM_METADATA_BYTES + 1];
    memcpy(gen, r.payload + 12, pm.metadata_len);
    gen[pm.metadata_len] = '\0';
    CHECK(json_balanced(gen));
    CHECK(strstr(gen, "53000") != NULL);
    CHECK(strstr(gen, FTP_PATH_CATALOGUE) != NULL);
    /* Issue #33's entry: COMP_METADATA_TYPE_EVENTS (4) pointing at the
     * events metadata file, so the discovery path that finds the catalogue
     * finds the event definitions with it. */
    CHECK(strstr(gen, "\"type\":4") != NULL);
    CHECK(strstr(gen, FTP_PATH_EVENTS) != NULL);

    /* A metadata query with a selector set is DENIED: the message has no
     * selector level here, and a query's spares are zero. */
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                                  &msg, pm.cfg->system_id,
                                  pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  MAVLINK_MSG_ID_COMPONENT_METADATA, 11.0f,
                                  0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, 2200000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_DENIED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMPONENT_METADATA) == 0);
}

/* ---- The events metadata file (issue #33) is the third served document:
 * it opens and reads over FTP like the others, and it defines the bound
 * events under the composed wire ids the EVENT frames actually carry — the
 * eventScope (this component's id, 190) with the profile eventIds — with
 * the identity arguments the Events interface puts first.
 */
static void test_events_metadata_file_defines_the_bound_events(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    /* The two reads below assume the document is longer than one data
     * chunk; if it ever shrinks, the second read's expectations change. */
    CHECK(pm.events_len > FTP_CHUNK);

    inject_ftp_path(40, MAV_FTP_OPCODE_OPENFILERO, FTP_PATH_EVENTS,
                    2000000ULL, &out);
    mavlink_file_transfer_protocol_t r;
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    uint8_t session = r.payload[2];
    CHECK(ftp_le32(r.payload + 12) == pm.events_len);

    char doc[PM_EVENTS_BYTES + 1];
    inject_ftp(41, MAV_FTP_OPCODE_READFILE, session, 0, FTP_CHUNK, NULL,
               2010000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[4] == FTP_CHUNK);
    memcpy(doc, r.payload + 12, FTP_CHUNK);
    inject_ftp(42, MAV_FTP_OPCODE_READFILE, session, FTP_CHUNK,
               (uint8_t)(pm.events_len - FTP_CHUNK), NULL, 2020000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[4] == pm.events_len - FTP_CHUNK);
    memcpy(doc + FTP_CHUNK, r.payload + 12, pm.events_len - FTP_CHUNK);
    doc[pm.events_len] = '\0';
    CHECK(json_balanced(doc));

    /* (190 << 24) | eventId: 3187671041, ...42, ...43 for completion,
     * raised and cleared; a Client resolving an EVENT frame's id finds its
     * name here. */
    CHECK(strstr(doc, "3187671041") != NULL);
    CHECK(strstr(doc, "activation_completed") != NULL);
    CHECK(strstr(doc, "fault_raised") != NULL);
    CHECK(strstr(doc, "fault_cleared") != NULL);
    CHECK(strstr(doc, "payload_id:uint16") != NULL);
    CHECK(strstr(doc, "function_id:uint16") != NULL);
    CHECK(strstr(doc, "instance_epoch:uint64") != NULL);

    /* CalcFileCRC32 answers the events file's own hash, same as the other
     * two documents. */
    inject_ftp_path(43, MAV_FTP_OPCODE_CALCFILECRC, FTP_PATH_EVENTS,
                    2030000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(ftp_le32(r.payload + 12) == pm.events_crc32);
}

/* ---- The CRC is one number across every surface that names it ---- */
static void test_crc32_agrees_across_the_surfaces(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    /* The polynomial's check value, pinned: reflected 0xEDB88320, initial 0,
     * no final XOR. */
    CHECK(crc32_local((const uint8_t *)"123456789", 9) == 0x2DFD2D88u);

    /* CalcFileCRC32 answers the number the status field carries. */
    inject_ftp_path(30, MAV_FTP_OPCODE_CALCFILECRC, FTP_PATH_CATALOGUE,
                    2000000ULL, &out);
    mavlink_file_transfer_protocol_t r;
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_ACK);
    CHECK(r.payload[4] == 4);
    CHECK(ftp_le32(r.payload + 12) == pm.catalogue_crc32);

    /* And the downloaded bytes hash to that same number, which is what
     * lets a Client accept the burst against the status. */
    char doc[PM_CATALOGUE_BYTES];
    uint16_t len = burst_catalogue(doc, 2500000ULL);
    CHECK(crc32_local((const uint8_t *)doc, len) == pm.catalogue_crc32);
}

/* ---- Refusals a confused Client can hit ---- */
static void test_unknown_path_and_opcode_are_answered(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    inject_ftp_path(40, MAV_FTP_OPCODE_OPENFILERO, "mftp:///nope.json",
                    2000000ULL, &out);
    mavlink_file_transfer_protocol_t r;
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_NAK);
    CHECK(r.payload[4] == 1);
    CHECK(r.payload[12] == MAV_FTP_ERR_FILENOTFOUND);

    inject_ftp(41, MAV_FTP_OPCODE_LISTDIRECTORY, 0, 0, 1,
               (const uint8_t *)"/", 2100000ULL, &out);
    CHECK(ftp_reply(&out, &r));
    CHECK(r.payload[3] == MAV_FTP_OPCODE_NAK);
    CHECK(r.payload[12] == MAV_FTP_ERR_UNKNOWNCOMMAND);

    /* A frame addressed to another component gets nothing, as for a
     * command. */
    mavlink_message_t msg;
    uint8_t payload[MAVLINK_MSG_FILE_TRANSFER_PROTOCOL_FIELD_PAYLOAD_LEN];
    memset(payload, 0, sizeof(payload));
    payload[3] = MAV_FTP_OPCODE_RESETSESSION;
    mavlink_msg_file_transfer_protocol_pack(TEST_REQ_SYSTEM_ID,
                                            TEST_REQ_COMPONENT_ID, &msg, 0,
                                            pm.cfg->system_id, 1, payload);
    payload_manager_handle_message(&pm, &msg, 2200000ULL, &out);
    CHECK(out.count == 0);
}

/* ---- A Client that never talks FTP sees the same wire as before ---- */
static void test_a_non_ftp_client_sees_the_same_wire(void)
{
    struct pm_emit out;
    pm_setup_bomb();

    payload_manager_announce_startup(&pm, 100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);

    payload_manager_tick(&pm, 200000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 0);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);

    /* The catalogue-status pull is still exactly one status and one ack —
     * the two frames it was before this feature, with the key fields now
     * filled instead of zero. */
    inject_request_catalogue(0.0f, 0.0f, 400000ULL, &out);
    CHECK(out.count == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_FILE_TRANSFER_PROTOCOL) == 0);
}

int main(void)
{
    test_ftp_open_burst_read_and_terminate();
    test_catalogue_document_names_the_build_row();
    test_catalogue_status_points_at_the_document();
    test_catalogue_status_echoes_the_correlation_key();
    test_component_metadata_names_the_general_file();
    test_events_metadata_file_defines_the_bound_events();
    test_crc32_agrees_across_the_surfaces();
    test_unknown_path_and_opcode_are_answered();
    test_a_non_ftp_client_sees_the_same_wire();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
