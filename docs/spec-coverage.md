# Spec coverage

This file lists what each RFC asks of a client, and the test that checks hx against it. The rules are paraphrased, and each one names its section. It covers requirements on clients, user agents and recipients of responses; requirements only on servers, proxies and caches are left out.

Each rule has one of these statuses:

- **tested**: a test checks it. Python tests in `tests/` run on both backends; C tests in `hx/tests/` cover hx only.
- **missing**: hx may follow the rule, but no test checks it.
- **deviation**: hx knowingly does something else.
- **n/a**: hx never does the thing the rule is about.

## RFC 9112: HTTP/1.1

### Parsing (2.2, 4, 5)

| § | Rule | Level | Status | Tests |
|---|---|---|---|---|
| 2.2 | A bare CR in a field is invalid, or is replaced with SP | MUST | tested | `test_http1_parsing.py::test_a_bare_cr_in_a_field_is_rejected` |
| 2.2 | Whitespace between the status line and the first field: reject, or ignore those lines | MUST | tested | `test_http1_parsing.py::test_whitespace_after_the_status_line_is_rejected`, `test_h1.c::test_whitespace_after_the_status_line_is_an_error` |
| 2.2 | A bare LF may be accepted as a line ending (hx refuses it) | MAY | tested | `test_http1_parsing.py::test_bare_lf_line_endings_are_rejected`, `test_connections.py::test_a_proxy_reply_with_bare_lf_line_endings_fails_without_waiting` |
| 2.2 | No bare CR is sent outside the content | MUST NOT | tested | `test_h1.c::test_a_newline_in_a_header_is_refused` |
| 4 | The reason phrase is ignored, and may be empty | SHOULD | tested | `test_h1.c::test_a_status_without_a_reason`, `test_responses.py::test_a_non_ascii_reason_phrase` |
| 5.2 | A user agent replaces each obs-fold with SP before using the value | MUST | tested | `test_http1_parsing.py::test_a_folded_header_is_joined_with_spaces`, `test_h1.c::test_a_folded_header_is_unfolded` and four more in `test_h1.c` |
| 5.2 | No line folding is sent | MUST NOT | tested | `test_h1.c::test_a_newline_in_a_header_is_refused` |

### Request line (3)

| § | Rule | Level | Status | Tests |
|---|---|---|---|---|
| 3.2 | Every HTTP/1.1 request has a Host field, sent once | MUST | tested | `test_h1.c::test_a_get_has_a_request_line_and_host`, `test_h1.c::test_a_given_host_is_not_added_again`, `test_bodies.py::test_a_set_host_header_is_sent_once` |
| 3.2.1 | To an origin server, the target is the path and query only | MUST | tested | `test_urls.py::test_a_urls_own_encoding_is_sent_unchanged` |
| 3.2.1 | An empty path is sent as `/` | MUST | tested | `test_urls.py::test_an_empty_path_is_sent_as_a_slash`, `…with_a_query…` |
| 3.2.2 | To a proxy (not CONNECT), the target is the absolute URI | MUST | tested | `test_connections.py::test_a_proxied_request_uses_the_absolute_url` |
| 3.2.3 | CONNECT sends only the host and port | MUST | tested | `test_tls.c::test_a_request_tunnels_through_a_proxy` |

### Message body (6, 7)

| § | Rule | Level | Status | Tests |
|---|---|---|---|---|
| 6.1 | A recipient can parse chunked | MUST | tested | `test_h1.c::test_a_chunked_body_is_decoded`, `test_torture.c` "a chunked response" |
| 6.3 | A request body has a valid Content-Length or is chunked | MUST | tested | `test_h1.c::test_a_body_gets_a_content_length`, `test_h1.c::test_an_upload_of_unknown_size_is_chunked`, `test_bodies.py::test_a_bodyless_post_or_put_sends_a_zero_length` |
| 6.2 | No Content-Length is sent with Transfer-Encoding | MUST NOT | tested | `test_upload.py::test_an_iterable_is_sent_chunked` |
| 6.3 (1) | Responses to HEAD, and 1xx, 204 and 304 responses, end at the header section | MUST | tested | `test_h1.c::test_a_head_response_has_no_body`, `test_responses.py::test_a_204_with_a_body_leaves_no_broken_connection`, `…304…`, `…head_answered_with_a_body…`, `test_h1.c::test_a_100_continue_is_not_the_response` |
| 6.3 (2) | A 2xx reply to CONNECT starts the tunnel; its Content-Length and Transfer-Encoding are ignored | MUST | tested | `test_tls.c::test_bytes_after_the_proxys_reply_are_a_tunnel_error`, `test_tls.c::test_a_tunnel_after_a_100_continue_is_used` |
| 6.3 (3) | Transfer-Encoding with Content-Length: Transfer-Encoding wins, or the message is an error (hx: error) | MUST | tested | `test_http1_parsing.py::test_content_length_with_chunked_is_rejected` |
| 6.3 (4) | A transfer coding other than chunked at the end means the body runs to the close (hx refuses codings other than chunked) | MUST | tested | `test_responses.py::test_gzip_as_a_transfer_coding_is_a_request_error`, `…gzip_then_chunked…` |
| 6.3 (5) | Duplicate Content-Length values: reject, or use the one value (hx: reject) | MUST | tested | `test_http1_parsing.py::test_two_content_lengths_are_rejected` |
| 6.3 (5) | An invalid Content-Length makes a user agent close the connection and discard the response | MUST | tested | `test_http1_parsing.py::test_a_letter_in_the_content_length_is_rejected`, `…negative_content_length…` |
| 6.3 (6) | A body shorter than its Content-Length is incomplete, and the connection is closed | MUST | tested | `test_h1.c::test_a_response_cut_short_is_an_error`, `test_stream.py::test_a_body_cut_short_raises` |
| 6.3 (8) | A response with no length runs to the close | MUST | tested | `test_h1.c::test_a_body_can_end_with_the_connection` |
| 7.1 | Large chunk sizes are parsed without overflow | MUST | tested | `test_http1_parsing.py::test_a_chunk_size_too_big_to_hold_is_rejected` |
| 7.1.1 | Unknown chunk extensions are ignored | MUST | tested | `test_http1_parsing.py::test_a_chunk_extension_is_ignored`, `…after_whitespace…` |
| 7.1.2 | Trailer fields after the last chunk are kept or dropped, and don't break framing | MAY | tested | `test_http1_parsing.py::test_trailer_fields_after_the_last_chunk_leave_the_connection_usable` |
| 7.2 | `x-gzip` is treated as `gzip` | SHOULD | tested | `test_responses.py::test_x_gzip_is_decoded_as_gzip` |

### Incomplete messages (8)

| § | Rule | Level | Status | Tests |
|---|---|---|---|---|
| 8 | A response cut short, or chunked that fails to decode, is recorded as incomplete | MUST | tested | `test_h1.c::test_a_response_cut_short_is_an_error`, `test_h1.c::test_garbage_is_an_error`, `test_http_versions.py::test_a_cut_off_gzip_body_is_an_error_over_every_version` |

### Connections (9)

| § | Rule | Level | Status | Tests |
|---|---|---|---|---|
| 9.2 | Each response goes to the oldest outstanding request | MUST | n/a | hx sends one request at a time on an HTTP/1.1 connection |
| 9.2 | Data on a connection with no outstanding request is not a response, and the connection should be closed | MUST NOT, SHOULD | tested | `test_connections.py::test_bytes_after_a_response_are_not_read_as_the_next_one` |
| 9.3 | `Connection: close` in a response ends the connection after it | MUST | tested | `test_client.c::test_connection_close_from_the_server_closes_it` |
| 9.3 | An HTTP/1.0 response without keep-alive ends the connection | MUST | tested | `test_connections.py::test_an_http_1_0_response_without_keep_alive_is_not_reused` |
| 9.3.1 | A non-idempotent request is not retried automatically, unless it is known not to have been applied | MUST NOT | deviation | `test_upload.py::test_an_in_memory_upload_on_a_closed_reused_connection_is_sent_again_whole` sends a POST again after a reused connection drops with no response; curl and browsers do the same |
| 9.3.1 | A failed automatic retry is not retried again | SHOULD NOT | tested | `test_connections.py::test_a_retry_that_fails_is_not_retried_again` |
| 9.3.2 | Pipelining rules | SHOULD, MUST NOT | n/a | hx does not pipeline |
| 9.5 | While sending a body, watch for an early response, and stop sending if the server is closing | SHOULD | tested | `test_client.c::test_a_response_before_the_whole_upload_closes_the_connection`, `test_upload.py::test_a_request_after_an_early_reply_that_closes_succeeds` |
| 9.6 | After sending `Connection: close`, send no more requests and close once the response is read | MUST | tested | `test_connections.py::test_a_request_sent_with_connection_close_does_not_leave_its_connection_for_reuse` |
| 9.6 | After receiving `Connection: close`, send no more requests and close | MUST | tested | `test_client.c::test_connection_close_from_the_server_closes_it` |
| 9.8 | A client sends a TLS closure alert before closing | MUST | tested | `test_tls.py::test_closing_a_tls_connection_sends_a_closure_alert` |
| 9.8 | Over TLS, a response with no length is complete only with a closure alert | SHOULD | tested | `test_tls.py::test_a_tls_body_without_a_length_ends_with_a_closure_alert`, `…is_cut_short_without_a_closure_alert` |
| 9.8 | Over TLS, a response is complete without a closure alert if its Content-Length or last chunk arrived | SHOULD | tested | `test_tls.py` `close_notify` and `no_close_notify` cases |
