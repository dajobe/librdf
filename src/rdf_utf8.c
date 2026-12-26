/* -*- Mode: c; c-basic-offset: 2 -*-
 *
 * rdf_utf8.c - RDF UTF8 / Unicode chars helper routines Implementation
 *
 * Copyright (C) 2000-2008, David Beckett http://www.dajobe.org/
 * Copyright (C) 2000-2004, University of Bristol, UK http://www.bristol.ac.uk/
 * 
 * This package is Free Software and part of Redland http://librdf.org/
 * 
 * It is licensed under the following three licenses as alternatives:
 *   1. GNU Lesser General Public License (LGPL) V2.1 or any newer version
 *   2. GNU General Public License (GPL) V2 or any newer version
 *   3. Apache License, V2.0 or any newer version
 * 
 * You may not use this file except in compliance with at least one of
 * the above three licenses.
 * 
 * See LICENSE.html or LICENSE.txt at the top of this package for the
 * complete terms and further detail along with the license texts for
 * the licenses in COPYING.LIB, COPYING and LICENSE-2.0.txt respectively.
 * 
 * 
 */


#ifdef HAVE_CONFIG_H
#include <rdf_config.h>
#endif

#ifdef WIN32
#include <win32_rdf_config.h>
#endif

#include <stdio.h>
#include <string.h>
#include <ctype.h> /* for isprint() */

#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif

#include <redland.h>
#include <rdf_utf8.h>


/**
 * SECTION:unicode
 * @section_id: redland-unicode
 * @title: Unicode
 * @short_description: Unicode utility functions.
 *
 * Utility functions to convert between UTF-8, full Unicode and Latin-1.
 * Redland uses UTF-8 for all string formats (except where noted) but
 * these may need to be converted to other Unicode encodings or downgraded
 * with loss to Latin-1.
 */


#ifndef STANDALONE

/**
 * librdf_unicode_char_to_utf8:
 * @c: Unicode character
 * @output: UTF-8 string buffer or NULL
 * @length: buffer size (will be truncated to size_t)
 *
 * Convert a Unicode character to UTF-8 encoding.
 * 
 * @deprecated: Use raptor_unicode_utf8_string_put_char() noting that
 * the length argument is a size_t.
 *
 * If buffer is NULL, then will calculate the length rather than
 * perform it.  This can be used by the caller to allocate space
 * and then re-call this function with the new buffer.
 * 
 * Return value: bytes written to output buffer or <0 on failure
 **/
int
librdf_unicode_char_to_utf8(librdf_unichar c, unsigned char *output, int length)
{
  return raptor_unicode_utf8_string_put_char(c, output,
                                             LIBRDF_BAD_CAST(size_t, length));
}



/**
 * librdf_utf8_to_unicode_char:
 * @output: Pointer to the Unicode character or NULL
 * @input: UTF-8 string buffer
 * @length: buffer size (will be truncated to size_t)
 *
 * Convert an UTF-8 encoded buffer to a Unicode character.
 * 
 * @deprecated: Use raptor_unicode_utf8_string_get_char() noting that
 * the arg order has changed to input, length (a size_t), output.
 *
 * If @output is NULL, then will calculate the number of bytes that
 * will be used from the input buffer and not perform the conversion.
 * 
 * Return value: bytes used from input buffer or <0 on failure
 **/
int
librdf_utf8_to_unicode_char(librdf_unichar *output, const unsigned char *input,
                            int length)
{
  return raptor_unicode_utf8_string_get_char(input,
                                             LIBRDF_BAD_CAST(size_t, length),
                                             output);
}


/**
 * librdf_utf8_to_latin1_2:
 * @input: UTF-8 string buffer
 * @length: buffer size
 * @discard: character to use to replace out of range characters or NUL (\0) to discard
 * @output_length: Pointer to variable to store resulting string length or NULL
 *
 * Convert a UTF-8 string to ISO Latin-1.
 * 
 * Converts the given UTF-8 string to the ISO Latin-1 subset of
 * Unicode (characters 0x00-0xff).  Out of range characters are
 * replaced with @discard unless it is NUL (\0).
 *
 * Conversion stops at the first NUL or after @length bytes.  It fails
 * if the last character is cut short.
 *
 * If @output_length is not NULL, the returned string length will be
 * stored there.
 *
 * Return value: pointer to new ISO Latin-1 string or NULL on failure
 **/
unsigned char*
librdf_utf8_to_latin1_2(const unsigned char *input, size_t length,
                        unsigned char discard,
                        size_t *output_length)
{
  size_t utf8_byte_length = 0;
  size_t i;
  size_t j;
  unsigned char *output;

  i = 0;
  while(i < length && input[i]) {
    int size = raptor_unicode_utf8_string_get_char(&input[i], length - i, NULL);
    /* The size is from the first byte only so fail if the last
     * character is cut short by the end of the buffer or a NUL
     */
    if(size <= 0 || LIBRDF_GOOD_CAST(size_t, size) > length - i)
      return NULL;
    for(j = 1; j < LIBRDF_GOOD_CAST(size_t, size); j++) {
      if(!input[i + j])
        return NULL;
    }

    i += LIBRDF_GOOD_CAST(size_t, size);
  }

  /* This is a maximal length; since chars may be discarded, the
   * actual length of the resulting can be shorter
   */
  utf8_byte_length = i;


  output = LIBRDF_MALLOC(unsigned char*, utf8_byte_length + 1);
  if(!output)
    return NULL;
  

  i = 0; j = 0;
  while(i < utf8_byte_length) {
    librdf_unichar c;

    int size = raptor_unicode_utf8_string_get_char(&input[i], length - i, &c);
    if(size <= 0) {
      LIBRDF_FREE(byte_string, output);
      return NULL;
    }

    if(c < 0x100)
      output[j++] = c;
    else {
      if(discard)
        output[j++] = discard;
    }
    i += LIBRDF_GOOD_CAST(size_t, size);
  } 
  output[j] = '\0';

  if(output_length)
    *output_length = j;
  
  return output;
}


/**
 * librdf_utf8_to_latin1:
 * @input: UTF-8 string buffer
 * @length: buffer size (will be truncated to size_t)
 * @output_length: Pointer to variable to store resulting string length or NULL
 *
 * Convert a UTF-8 string to ISO Latin-1.
 * 
 * Converts the given UTF-8 string to the ISO Latin-1 subset of
 * Unicode (characters 0x00-0xff), discarding any out of range
 * characters.
 *
 * @deprecated for librdf_utf8_to_latin1_2() that takes and returns
 * size_t sizes and allows replacing of out of range characters.
 *
 * If @output_length is not NULL, the returned string length
 * will be stored there.
 *
 * Return value: pointer to new ISO Latin-1 string or NULL on failure
 **/
unsigned char*
librdf_utf8_to_latin1(const unsigned char *input, int length,
                      int *output_length)
{
  unsigned char* output_buffer;
  size_t soutput_length = 0;

  output_buffer = librdf_utf8_to_latin1_2(input,
                                          LIBRDF_BAD_CAST(size_t, length),
                                          '\0',
                                          &soutput_length);
  if(output_length)
    *output_length = LIBRDF_BAD_CAST(int, soutput_length);

  return output_buffer;
}


/**
 * librdf_latin1_to_utf8_2:
 * @input: ISO Latin-1 string buffer
 * @length: buffer size
 * @output_length: Pointer to variable to store resulting string length or NULL
 *
 * Convert an ISO Latin-1 encoded string to UTF-8.
 * 
 * Converts the given ISO Latin-1 string to an UTF-8 encoded string
 * representing the same content.  This is lossless.
 *
 * Conversion stops at the first NUL or after @length bytes.
 *
 * If @output_length is not NULL, the returned string length will be
 * stored there.
 *
 * Return value: pointer to new UTF-8 string or NULL on failure
 **/
unsigned char*
librdf_latin1_to_utf8_2(const unsigned char *input, size_t length,
                        size_t *output_length)
{
  size_t utf8_length = 0;
  size_t i;
  size_t j;
  unsigned char *output;

  for(i = 0; i < length && input[i]; i++) {
    int size = raptor_unicode_utf8_string_put_char(input[i], NULL, 0);
    if(size <= 0)
      return NULL;

    utf8_length += LIBRDF_GOOD_CAST(size_t, size);
  }

  output = LIBRDF_MALLOC(unsigned char*, utf8_length + 1);
  if(!output)
    return NULL;
  

  j = 0;
  for(i = 0; i < length && input[i]; i++) {
    int size = raptor_unicode_utf8_string_put_char(input[i], &output[j],
                                                   utf8_length - j);
    if(size <= 0) {
      LIBRDF_FREE(byte_string, output);
      return NULL;
    }

    j += LIBRDF_GOOD_CAST(size_t, size);
  } 
  output[j] = '\0';

  if(output_length)
    *output_length = j;
  
  return output;
}


/**
 * librdf_latin1_to_utf8:
 * @input: ISO Latin-1 string buffer
 * @length: buffer size (will be truncated to size_t)
 * @output_length: Pointer to variable to store resulting string length or NULL
 *
 * Convert an ISO Latin-1 encoded string to UTF-8.
 * 
 * Converts the given ISO Latin-1 string to an UTF-8 encoded string
 * representing the same content.  This is lossless.
 * 
 * @deprecated for librdf_latin1_to_utf8_2() that takes and returns
 * size_t sizes.
 *
 * If @output_length is not NULL, the returned string length will be
 * stored there.
 *
 * Return value: pointer to new UTF-8 string or NULL on failure
 **/
unsigned char*
librdf_latin1_to_utf8(const unsigned char *input, int length,
                      int *output_length)
{
  unsigned char* output_buffer;
  size_t soutput_length = 0;

  output_buffer = librdf_latin1_to_utf8_2(input,
                                          LIBRDF_BAD_CAST(size_t, length),
                                          &soutput_length);
  if(output_length)
    *output_length = LIBRDF_BAD_CAST(int, soutput_length);

  return output_buffer;
}

/**
 * librdf_utf8_print:
 * @input: UTF-8 string buffer
 * @length: buffer size (will be truncated to size_t)
 * @stream: FILE* stream
 *
 * Print a UTF-8 string to a stream.
 * 
 * Pretty prints the UTF-8 string in a pseudo-C character
 * format like \u<emphasis>hex digits</emphasis> when the characters fail
 * the isprint() test.
 **/
void
librdf_utf8_print(const unsigned char *input, int length, FILE *stream)
{
  int i = 0;
  
  while(i < length && *input) {
    librdf_unichar c;
    size_t slen = LIBRDF_BAD_CAST(size_t, length - i);

    int size = raptor_unicode_utf8_string_get_char(input, slen, &c);
    if(size <= 0)
      return;

    if(c < 0x100) {
      int cchar = (int)c;
      if(isprint(cchar))
        fputc(cchar, stream);
      else
        fprintf(stream, "\\u%02X", cchar);
    } else if (c < 0x10000)
      fprintf(stream, "\\u%04X", (unsigned int)c);
    else
      fprintf(stream, "\\U%08X", (unsigned int)c);
    input += size;
    i += size;
  }
}

#endif


/* TEST CODE */


#ifdef STANDALONE

/* static prototypes */
void librdf_bad_string_print(const unsigned char *input, int length, FILE *stream);
int main(int argc, char *argv[]);

static const struct length_test {
  int from_latin1;
  const char *input;
  size_t input_length;
  const char *expected; /* NULL if the conversion must fail */
} length_tests[] = {
  { 0, "abc", 3, "abc" },
  { 0, "abc", 4, "abc" },
  { 0, "abc", 2, "ab" },
  { 0, "ab" "\xc3\xa9", 4, "ab" "\xe9" },
  { 0, "ab" "\xc3", 3, NULL },
  { 0, "ab" "\xc3", 4, NULL },
  { 0, "\xe2\x82", 2, NULL },
  { 0, "\xe2\x82", 3, NULL },
  { 0, "\xfc", 1, NULL },
  { 1, "abc", 3, "abc" },
  { 1, "abc", 2, "ab" },
  { 1, "ab" "\xe9", 3, "ab" "\xc3\xa9" }
};

void
librdf_bad_string_print(const unsigned char *input, int length, FILE *stream)
{
  while(*input && length>0) {
    char c=*input;
    if(isprint(c))
      fputc(c, stream);
    else
      fprintf(stream, "\\x%02X", (c & 0xff));
    input++;
    length--;
  }
}


int
main(int argc, char *argv[]) 
{
  const char *program = librdf_basename((const char*)argv[0]);
  librdf_unichar c;
  const unsigned char test_utf8_string[] = "Lib" "\xc3\xa9" "ration costs " "\xe2\x82\xac" "3.50";
  int test_utf8_string_length = strlen((const char*)test_utf8_string);
  const unsigned char result_latin1_string[] = "Lib" "\xe9" "ration costs 3.50";
  int result_latin1_string_length=strlen((const char*)result_latin1_string);
  const unsigned char result_utf8_string[] = "Lib" "\xc3\xa9" "ration costs 3.50";
  int result_utf8_string_length = strlen((const char*)result_utf8_string);
  
  int i;
  unsigned char *latin1_string;
  size_t latin1_string_length;
  unsigned char *utf8_string;
  size_t utf8_string_length;
  int failures = 0;
  int verbose = 0;

  latin1_string = librdf_utf8_to_latin1_2(test_utf8_string, 
                                          test_utf8_string_length,
                                          '\0',
                                          &latin1_string_length);
  if(!latin1_string) {
    fprintf(stderr, "%s: librdf_utf8_to_latin1 FAILED to convert UTF-8 string '", program);
    librdf_bad_string_print(test_utf8_string, test_utf8_string_length, stderr);
    fputs("' to Latin-1\n", stderr);
    failures++;
  }

  if(memcmp(latin1_string, result_latin1_string, result_latin1_string_length)) {
    fprintf(stderr, "%s: librdf_utf8_to_latin1 FAILED to convert UTF-8 string '", program);
    librdf_utf8_print(test_utf8_string, test_utf8_string_length, stderr);
    fprintf(stderr, "' to Latin-1 - returned '%s' but expected '%s'\n",
            latin1_string, result_latin1_string);
    failures++;
  }

  if(verbose) {
    fprintf(stderr, "%s: librdf_utf8_to_latin1 converted UTF-8 string '",
            program);
    librdf_utf8_print(test_utf8_string, test_utf8_string_length, stderr);
    fprintf(stderr, "' to Latin-1 string '%s' OK\n", latin1_string);
  }
  

  utf8_string = librdf_latin1_to_utf8_2(latin1_string, latin1_string_length,
                                        &utf8_string_length);
  if(!utf8_string) {
    fprintf(stderr, "%s: librdf_latin1_to_utf8 FAILED to convert Latin-1 string '%s' to UTF-8\n", program, latin1_string);
    failures++;
  }

  if(memcmp(utf8_string, result_utf8_string, result_utf8_string_length)) {
    fprintf(stderr, "%s: librdf_latin1_to_utf8 FAILED to convert Latin-1 string '%s' to UTF-8 - returned '", program, latin1_string);
    librdf_utf8_print(utf8_string, utf8_string_length, stderr);
    fputs("' but expected '", stderr);
    librdf_utf8_print(result_utf8_string, result_utf8_string_length, stderr);
    fputs("'\n", stderr);
    failures++;
  }

  if(verbose) {
    fprintf(stderr, "%s: librdf_latin1_to_utf8 converted Latin-1 string '%s' to UTF-8 string '", program, latin1_string);
    librdf_utf8_print(utf8_string, utf8_string_length, stderr);
    fputs("' OK\n", stderr);
  }

  LIBRDF_FREE(char*, latin1_string);
  LIBRDF_FREE(char*, utf8_string);

  /* Input must not be read past the given length.  The buffers are
   * exactly that size so a memory checker can see it.
   */
  for(i = 0; i < (int)(sizeof(length_tests) / sizeof(length_tests[0])); i++) {
    const struct length_test *t = &length_tests[i];
    unsigned char *input;
    unsigned char *result;
    size_t result_length = 0;

    input = LIBRDF_MALLOC(unsigned char*, t->input_length);
    if(!input) {
      failures++;
      break;
    }
    memcpy(input, t->input, t->input_length);

    if(t->from_latin1)
      result = librdf_latin1_to_utf8_2(input, t->input_length, &result_length);
    else
      result = librdf_utf8_to_latin1_2(input, t->input_length, '\0',
                                       &result_length);

    if(!result != !t->expected ||
       (result && (result_length != strlen(t->expected) ||
                   memcmp(result, t->expected, result_length)))) {
      fprintf(stderr, "%s: length test %d of '", program, i);
      librdf_bad_string_print((const unsigned char*)t->input,
                              (int)t->input_length, stderr);
      fprintf(stderr, "' FAILED - returned '%s' but expected '%s'\n",
              result ? (const char*)result : "(NULL)",
              t->expected ? t->expected : "(NULL)");
      failures++;
    }

    if(result)
      LIBRDF_FREE(char*, result);
    LIBRDF_FREE(char*, input);
  }

#ifdef LIBRDF_MEMORY_DEBUG 
  librdf_memory_report(stderr);
#endif
 
  return failures;
}

#endif
