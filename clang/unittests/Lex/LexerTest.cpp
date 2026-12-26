//===- unittests/Lex/LexerTest.cpp ------ Lexer tests ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/Lex/Lexer.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/FileManager.h"
#include "clang/Basic/LangOptions.h"
#include "clang/Basic/SourceLocation.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Basic/TargetInfo.h"
#include "clang/Basic/TargetOptions.h"
#include "clang/Basic/TokenKinds.h"
#include "clang/Lex/HeaderSearch.h"
#include "clang/Lex/HeaderSearchOptions.h"
#include "clang/Lex/LiteralSupport.h"
#include "clang/Lex/MacroArgs.h"
#include "clang/Lex/MacroInfo.h"
#include "clang/Lex/ModuleLoader.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Lex/PreprocessorOptions.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Testing/Annotations/Annotations.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace clang;
using testing::ElementsAre;

// The test fixture.
class LexerTest : public ::testing::Test {
protected:
  LexerTest()
      : FileMgr(FileMgrOpts),
        Diags(DiagnosticIDs::create(), DiagOpts, new IgnoringDiagConsumer()),
        SourceMgr(Diags, FileMgr), TargetOpts([] {
          TargetOptions TargetOpts;
          TargetOpts.Triple = "x86_64-apple-darwin11.1.0";
          return TargetOpts;
        }()),
        Target(TargetInfo::CreateTargetInfo(Diags, TargetOpts)),
        HeaderInfo(HSOpts, SourceMgr, Diags, LangOpts, Target.get()),
        PP(std::make_unique<Preprocessor>(PPOpts, Diags, LangOpts, SourceMgr,
                                          HeaderInfo, ModLoader)) {}

  void InitializePP(StringRef Source) {
    std::unique_ptr<llvm::MemoryBuffer> Buf =
        llvm::MemoryBuffer::getMemBuffer(Source);
    SourceMgr.setMainFileID(SourceMgr.createFileID(std::move(Buf)));

    if (!PreDefines.empty())
      PP->setPredefines(PreDefines);
    PP->Initialize(*Target);
    PP->EnterMainSourceFile();
  }

  // Lex another source in the same test: a Preprocessor initializes its
  // target only once, so each source gets a fresh one.
  void ResetPP() {
    SourceMgr.clearIDTables();
    PP = std::make_unique<Preprocessor>(PPOpts, Diags, LangOpts, SourceMgr,
                                        HeaderInfo, ModLoader);
  }

  std::vector<Token> Lex(StringRef Source) {
    InitializePP(Source);

    std::vector<Token> toks;
    PP->LexTokensUntilEOF(&toks);

    return toks;
  }

  std::vector<Token> CheckLex(StringRef Source,
                              ArrayRef<tok::TokenKind> ExpectedTokens) {
    auto toks = Lex(Source);
    EXPECT_EQ(ExpectedTokens.size(), toks.size());
    for (unsigned i = 0, e = ExpectedTokens.size(); i != e; ++i) {
      EXPECT_EQ(ExpectedTokens[i], toks[i].getKind());
    }

    return toks;
  }

  bool MainFileIsMultipleIncludeGuarded(StringRef Filename, StringRef Source) {
    FileEntryRef FE = FileMgr.getVirtualFileRef(Filename, Source.size(), 0);
    SourceMgr.setMainFileID(
        SourceMgr.createFileID(FE, SourceLocation(), SrcMgr::C_User));
    SourceMgr.overrideFileContents(
        FE, llvm::MemoryBuffer::getMemBufferCopy(Source, Filename));

    TrivialModuleLoader ModLoader;
    HeaderSearchOptions HSOpts;
    HeaderSearch HeaderInfo(HSOpts, SourceMgr, Diags, LangOpts, Target.get());
    PreprocessorOptions PPOpts;
    std::unique_ptr<Preprocessor> LocalPP = std::make_unique<Preprocessor>(
        PPOpts, Diags, LangOpts, SourceMgr, HeaderInfo, ModLoader,
        /*IILookup=*/nullptr,
        /*OwnsHeaderSearch=*/false);
    if (!PreDefines.empty())
      LocalPP->setPredefines(PreDefines);
    LocalPP->Initialize(*Target);
    LocalPP->EnterMainSourceFile();
    std::vector<Token> Toks;
    LocalPP->LexTokensUntilEOF(&Toks);
    return LocalPP->getHeaderSearchInfo().isFileMultipleIncludeGuarded(FE);
  }

  std::string getSourceText(Token Begin, Token End) {
    bool Invalid;
    StringRef Str =
        Lexer::getSourceText(CharSourceRange::getTokenRange(SourceRange(
                                    Begin.getLocation(), End.getLocation())),
                             SourceMgr, LangOpts, &Invalid);
    if (Invalid)
      return "<INVALID>";
    return std::string(Str);
  }

  FileSystemOptions FileMgrOpts;
  FileManager FileMgr;
  DiagnosticOptions DiagOpts;
  DiagnosticsEngine Diags;
  SourceManager SourceMgr;
  LangOptions LangOpts;
  TargetOptions TargetOpts;
  IntrusiveRefCntPtr<TargetInfo> Target;
  HeaderSearchOptions HSOpts;
  HeaderSearch HeaderInfo;
  TrivialModuleLoader ModLoader;
  PreprocessorOptions PPOpts;
  std::unique_ptr<Preprocessor> PP;
  std::string PreDefines;
};

TEST_F(LexerTest, EnterTokenStreamModes) {
  InitializePP("#define VALUE 42\nVALUE\n");

  Token Macro;
  PP->LexUnexpandedToken(Macro);
  ASSERT_EQ(PP->getSpelling(Macro), "VALUE");

  Token Result;
  PP->EnterTokenStream(Macro, TokenStreamMode::AllowMacroExpansion);
  PP->Lex(Result);
  EXPECT_EQ(PP->getSpelling(Result), "42");
  EXPECT_FALSE(Result.getFlag(Token::IsReinjected));

  PP->EnterTokenStream(Macro, TokenStreamMode::AllowMacroExpansion);
  PP->LexUnexpandedToken(Result);
  EXPECT_EQ(PP->getSpelling(Result), "VALUE");

  PP->EnterTokenStream(Macro, TokenStreamMode::DisableMacroExpansion);
  PP->Lex(Result);
  EXPECT_EQ(PP->getSpelling(Result), "VALUE");
  EXPECT_FALSE(Result.getFlag(Token::IsReinjected));

  auto Tokens = std::make_unique<Token[]>(1);
  Tokens[0] = Macro;
  PP->EnterTokenStream(std::move(Tokens), 1, TokenStreamMode::Reinject);
  PP->Lex(Result);
  EXPECT_EQ(PP->getSpelling(Result), "VALUE");
  EXPECT_TRUE(Result.getFlag(Token::IsReinjected));
}

TEST_F(LexerTest, GetSourceTextExpandsToMaximumInMacroArgument) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(f(M(i)))",
                                     ExpectedTokens);

  EXPECT_EQ("M(i)", getSourceText(toks[2], toks[2]));
}

TEST_F(LexerTest, GetSourceTextExpandsToMaximumInMacroArgumentForEndOfMacro) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(M(i) c)",
                                     ExpectedTokens);

  EXPECT_EQ("M(i)", getSourceText(toks[0], toks[0]));
}

TEST_F(LexerTest, GetSourceTextExpandsInMacroArgumentForBeginOfMacro) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(c c M(i))",
                                     ExpectedTokens);

  EXPECT_EQ("c M(i)", getSourceText(toks[1], toks[2]));
}

TEST_F(LexerTest, GetSourceTextExpandsInMacroArgumentForEndOfMacro) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(M(i) c c)",
                                     ExpectedTokens);

  EXPECT_EQ("M(i) c", getSourceText(toks[0], toks[1]));
}

TEST_F(LexerTest, GetSourceTextInSeparateFnMacros) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(c M(i)) M(M(i) c)",
                                     ExpectedTokens);

  EXPECT_EQ("<INVALID>", getSourceText(toks[1], toks[2]));
}

TEST_F(LexerTest, GetSourceTextWorksAcrossTokenPastes) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "#define C(x) M(x##c)\n"
                                     "M(f(C(i)))",
                                     ExpectedTokens);

  EXPECT_EQ("C(i)", getSourceText(toks[2], toks[2]));
}

TEST_F(LexerTest, GetSourceTextExpandsAcrossMultipleMacroCalls) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "f(M(M(i)))",
                                     ExpectedTokens);
  EXPECT_EQ("M(M(i))", getSourceText(toks[2], toks[2]));
}

TEST_F(LexerTest, GetSourceTextInMiddleOfMacroArgument) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "M(f(i))",
                                     ExpectedTokens);
  EXPECT_EQ("i", getSourceText(toks[2], toks[2]));
}

TEST_F(LexerTest, GetSourceTextExpandsAroundDifferentMacroCalls) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "#define C(x) x\n"
                                     "f(C(M(i)))",
                                     ExpectedTokens);
  EXPECT_EQ("C(M(i))", getSourceText(toks[2], toks[2]));
}

TEST_F(LexerTest, GetSourceTextOnlyExpandsIfFirstTokenInMacro) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "#define C(x) c x\n"
                                     "f(C(M(i)))",
                                     ExpectedTokens);
  EXPECT_EQ("M(i)", getSourceText(toks[3], toks[3]));
}

TEST_F(LexerTest, GetSourceTextExpandsRecursively) {
  std::vector<tok::TokenKind> ExpectedTokens;
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::l_paren);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_paren);

  std::vector<Token> toks = CheckLex("#define M(x) x\n"
                                     "#define C(x) c M(x)\n"
                                     "C(f(M(i)))",
                                     ExpectedTokens);
  EXPECT_EQ("M(i)", getSourceText(toks[3], toks[3]));
}

TEST_F(LexerTest, LexAPI) {
  std::vector<tok::TokenKind> ExpectedTokens;
  // Line 1 (after the #defines)
  ExpectedTokens.push_back(tok::l_square);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_square);
  ExpectedTokens.push_back(tok::l_square);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::r_square);
  // Line 2
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::identifier);

  std::vector<Token> toks = CheckLex("#define M(x) [x]\n"
                                     "#define N(x) x\n"
                                     "#define INN(x) x\n"
                                     "#define NOF1 INN(val)\n"
                                     "#define NOF2 val\n"
                                     "M(foo) N([bar])\n"
                                     "N(INN(val)) N(NOF1) N(NOF2) N(val)",
                                     ExpectedTokens);

  SourceLocation lsqrLoc = toks[0].getLocation();
  SourceLocation idLoc = toks[1].getLocation();
  SourceLocation rsqrLoc = toks[2].getLocation();
  CharSourceRange macroRange = SourceMgr.getExpansionRange(lsqrLoc);

  SourceLocation Loc;
  EXPECT_TRUE(Lexer::isAtStartOfMacroExpansion(lsqrLoc, SourceMgr, LangOpts, &Loc));
  EXPECT_EQ(Loc, macroRange.getBegin());
  EXPECT_FALSE(Lexer::isAtStartOfMacroExpansion(idLoc, SourceMgr, LangOpts));
  EXPECT_FALSE(Lexer::isAtEndOfMacroExpansion(idLoc, SourceMgr, LangOpts));
  EXPECT_TRUE(Lexer::isAtEndOfMacroExpansion(rsqrLoc, SourceMgr, LangOpts, &Loc));
  EXPECT_EQ(Loc, macroRange.getEnd());
  EXPECT_TRUE(macroRange.isTokenRange());

  CharSourceRange range = Lexer::makeFileCharRange(
           CharSourceRange::getTokenRange(lsqrLoc, idLoc), SourceMgr, LangOpts);
  EXPECT_TRUE(range.isInvalid());
  range = Lexer::makeFileCharRange(CharSourceRange::getTokenRange(idLoc, rsqrLoc),
                                   SourceMgr, LangOpts);
  EXPECT_TRUE(range.isInvalid());
  range = Lexer::makeFileCharRange(CharSourceRange::getTokenRange(lsqrLoc, rsqrLoc),
                                   SourceMgr, LangOpts);
  EXPECT_TRUE(!range.isTokenRange());
  EXPECT_EQ(range.getAsRange(),
            SourceRange(macroRange.getBegin(),
                        macroRange.getEnd().getLocWithOffset(1)));

  StringRef text = Lexer::getSourceText(
                               CharSourceRange::getTokenRange(lsqrLoc, rsqrLoc),
                               SourceMgr, LangOpts);
  EXPECT_EQ(text, "M(foo)");

  SourceLocation macroLsqrLoc = toks[3].getLocation();
  SourceLocation macroIdLoc = toks[4].getLocation();
  SourceLocation macroRsqrLoc = toks[5].getLocation();
  SourceLocation fileLsqrLoc = SourceMgr.getSpellingLoc(macroLsqrLoc);
  SourceLocation fileIdLoc = SourceMgr.getSpellingLoc(macroIdLoc);
  SourceLocation fileRsqrLoc = SourceMgr.getSpellingLoc(macroRsqrLoc);

  range = Lexer::makeFileCharRange(
      CharSourceRange::getTokenRange(macroLsqrLoc, macroIdLoc),
      SourceMgr, LangOpts);
  EXPECT_EQ(SourceRange(fileLsqrLoc, fileIdLoc.getLocWithOffset(3)),
            range.getAsRange());

  range = Lexer::makeFileCharRange(CharSourceRange::getTokenRange(macroIdLoc, macroRsqrLoc),
                                   SourceMgr, LangOpts);
  EXPECT_EQ(SourceRange(fileIdLoc, fileRsqrLoc.getLocWithOffset(1)),
            range.getAsRange());

  macroRange = SourceMgr.getExpansionRange(macroLsqrLoc);
  range = Lexer::makeFileCharRange(
                     CharSourceRange::getTokenRange(macroLsqrLoc, macroRsqrLoc),
                     SourceMgr, LangOpts);
  EXPECT_EQ(SourceRange(macroRange.getBegin(), macroRange.getEnd().getLocWithOffset(1)),
            range.getAsRange());

  text = Lexer::getSourceText(
          CharSourceRange::getTokenRange(SourceRange(macroLsqrLoc, macroIdLoc)),
          SourceMgr, LangOpts);
  EXPECT_EQ(text, "[bar");


  SourceLocation idLoc1 = toks[6].getLocation();
  SourceLocation idLoc2 = toks[7].getLocation();
  SourceLocation idLoc3 = toks[8].getLocation();
  SourceLocation idLoc4 = toks[9].getLocation();
  EXPECT_EQ("INN", Lexer::getImmediateMacroName(idLoc1, SourceMgr, LangOpts));
  EXPECT_EQ("INN", Lexer::getImmediateMacroName(idLoc2, SourceMgr, LangOpts));
  EXPECT_EQ("NOF2", Lexer::getImmediateMacroName(idLoc3, SourceMgr, LangOpts));
  EXPECT_EQ("N", Lexer::getImmediateMacroName(idLoc4, SourceMgr, LangOpts));
}

TEST_F(LexerTest, MainFileHeaderGuardedWithCPlusPlusModules) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlusModules = true;

  EXPECT_TRUE(MainFileIsMultipleIncludeGuarded("guarded.h", "#ifndef GUARD\n"
                                                            "#define GUARD\n"
                                                            "int x;\n"
                                                            "#endif\n"));
}

TEST_F(LexerTest, HandlesSplitTokens) {
  std::vector<tok::TokenKind> ExpectedTokens;
  // Line 1 (after the #defines)
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::less);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::less);
  ExpectedTokens.push_back(tok::greatergreater);
  // Line 2
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::less);
  ExpectedTokens.push_back(tok::identifier);
  ExpectedTokens.push_back(tok::less);
  ExpectedTokens.push_back(tok::greatergreater);

  std::vector<Token> toks = CheckLex("#define TY ty\n"
                                     "#define RANGLE ty<ty<>>\n"
                                     "TY<ty<>>\n"
                                     "RANGLE",
                                     ExpectedTokens);

  SourceLocation outerTyLoc = toks[0].getLocation();
  SourceLocation innerTyLoc = toks[2].getLocation();
  SourceLocation gtgtLoc = toks[4].getLocation();
  // Split the token to simulate the action of the parser and force creation of
  // an `ExpansionTokenRange`.
  SourceLocation rangleLoc = PP->SplitToken(gtgtLoc, 1);

  // Verify that it only captures the first greater-then and not the second one.
  CharSourceRange range = Lexer::makeFileCharRange(
      CharSourceRange::getTokenRange(innerTyLoc, rangleLoc), SourceMgr,
      LangOpts);
  EXPECT_TRUE(range.isCharRange());
  EXPECT_EQ(range.getAsRange(),
            SourceRange(innerTyLoc, gtgtLoc.getLocWithOffset(1)));

  // Verify case where range begins in a macro expansion.
  range = Lexer::makeFileCharRange(
      CharSourceRange::getTokenRange(outerTyLoc, rangleLoc), SourceMgr,
      LangOpts);
  EXPECT_TRUE(range.isCharRange());
  EXPECT_EQ(range.getAsRange(),
            SourceRange(SourceMgr.getExpansionLoc(outerTyLoc),
                        gtgtLoc.getLocWithOffset(1)));

  SourceLocation macroInnerTyLoc = toks[7].getLocation();
  SourceLocation macroGtgtLoc = toks[9].getLocation();
  // Split the token to simulate the action of the parser and force creation of
  // an `ExpansionTokenRange`.
  SourceLocation macroRAngleLoc = PP->SplitToken(macroGtgtLoc, 1);

  // Verify that it fails (because it only captures the first greater-then and
  // not the second one, so it doesn't span the entire macro expansion).
  range = Lexer::makeFileCharRange(
      CharSourceRange::getTokenRange(macroInnerTyLoc, macroRAngleLoc),
      SourceMgr, LangOpts);
  EXPECT_TRUE(range.isInvalid());
}

TEST_F(LexerTest, DontMergeMacroArgsFromDifferentMacroFiles) {
  std::vector<Token> toks =
      Lex("#define helper1 0\n"
          "void helper2(const char *, ...);\n"
          "#define M1(a, ...) helper2(a, ##__VA_ARGS__)\n"
          "#define M2(a, ...) M1(a, helper1, ##__VA_ARGS__)\n"
          "void f1() { M2(\"a\", \"b\"); }");

  // Check the file corresponding to the "helper1" macro arg in M2.
  //
  // The lexer used to report its size as 31, meaning that the end of the
  // expansion would be on the *next line* (just past `M2("a", "b")`). Make
  // sure that we get the correct end location (the comma after "helper1").
  SourceLocation helper1ArgLoc = toks[20].getLocation();
  EXPECT_EQ(SourceMgr.getFileIDSize(SourceMgr.getFileID(helper1ArgLoc)), 8U);
}

TEST_F(LexerTest, DontOverallocateStringifyArgs) {
  InitializePP("\"StrArg\", 5, 'C'");

  llvm::BumpPtrAllocator Allocator;
  std::array<IdentifierInfo *, 3> ParamList;
  MacroInfo *MI = PP->AllocateMacroInfo({});
  MI->setIsFunctionLike();
  MI->setParameterList(ParamList, Allocator);
  EXPECT_EQ(3u, MI->getNumParams());
  EXPECT_TRUE(MI->isFunctionLike());

  Token Eof;
  Eof.setKind(tok::eof);
  std::vector<Token> ArgTokens;
  while (1) {
    Token tok;
    PP->Lex(tok);
    if (tok.is(tok::eof)) {
      ArgTokens.push_back(Eof);
      break;
    }
    if (tok.is(tok::comma))
      ArgTokens.push_back(Eof);
    else
      ArgTokens.push_back(tok);
  }

  auto MacroArgsDeleter = [this](MacroArgs *M) { M->destroy(*PP); };
  std::unique_ptr<MacroArgs, decltype(MacroArgsDeleter)> MA(
      MacroArgs::create(MI, ArgTokens, false, *PP), MacroArgsDeleter);
  auto StringifyArg = [&](int ArgNo) {
    return MA->StringifyArgument(MA->getUnexpArgument(ArgNo), *PP,
                                 /*Charify=*/false, {}, {});
  };
  Token Result = StringifyArg(0);
  EXPECT_EQ(tok::string_literal, Result.getKind());
  EXPECT_STREQ("\"\\\"StrArg\\\"\"", Result.getLiteralData());
  Result = StringifyArg(1);
  EXPECT_EQ(tok::string_literal, Result.getKind());
  EXPECT_STREQ("\"5\"", Result.getLiteralData());
  Result = StringifyArg(2);
  EXPECT_EQ(tok::string_literal, Result.getKind());
  EXPECT_STREQ("\"'C'\"", Result.getLiteralData());
#if !defined(NDEBUG) && GTEST_HAS_DEATH_TEST
  EXPECT_DEATH(StringifyArg(3), "Invalid arg #");
#endif
}

TEST_F(LexerTest, IsNewLineEscapedValid) {
  auto hasNewLineEscaped = [](const char *S) {
    return Lexer::isNewLineEscaped(S, S + strlen(S) - 1);
  };

  EXPECT_TRUE(hasNewLineEscaped("\\\r"));
  EXPECT_TRUE(hasNewLineEscaped("\\\n"));
  EXPECT_TRUE(hasNewLineEscaped("\\\r\n"));
  EXPECT_TRUE(hasNewLineEscaped("\\\n\r"));
  EXPECT_TRUE(hasNewLineEscaped("\\ \t\v\f\r"));
  EXPECT_TRUE(hasNewLineEscaped("\\ \t\v\f\r\n"));

  EXPECT_FALSE(hasNewLineEscaped("\\\r\r"));
  EXPECT_FALSE(hasNewLineEscaped("\\\r\r\n"));
  EXPECT_FALSE(hasNewLineEscaped("\\\n\n"));
  EXPECT_FALSE(hasNewLineEscaped("\r"));
  EXPECT_FALSE(hasNewLineEscaped("\n"));
  EXPECT_FALSE(hasNewLineEscaped("\r\n"));
  EXPECT_FALSE(hasNewLineEscaped("\n\r"));
  EXPECT_FALSE(hasNewLineEscaped("\r\r"));
  EXPECT_FALSE(hasNewLineEscaped("\n\n"));
}

TEST_F(LexerTest, GetBeginningOfTokenWithEscapedNewLine) {
  // Each line should have the same length for
  // further offset calculation to be more straightforward.
  const unsigned IdentifierLength = 8;
  std::string TextToLex = "rabarbar\n"
                          "foo\\\nbar\n"
                          "foo\\\rbar\n"
                          "fo\\\r\nbar\n"
                          "foo\\\n\rba\n";
  std::vector<tok::TokenKind> ExpectedTokens{5, tok::identifier};
  std::vector<Token> LexedTokens = CheckLex(TextToLex, ExpectedTokens);

  for (const Token &Tok : LexedTokens) {
    FileIDAndOffset OriginalLocation =
        SourceMgr.getDecomposedLoc(Tok.getLocation());
    for (unsigned Offset = 0; Offset < IdentifierLength; ++Offset) {
      SourceLocation LookupLocation =
          Tok.getLocation().getLocWithOffset(Offset);

      FileIDAndOffset FoundLocation = SourceMgr.getDecomposedExpansionLoc(
          Lexer::GetBeginningOfToken(LookupLocation, SourceMgr, LangOpts));

      // Check that location returned by the GetBeginningOfToken
      // is the same as original token location reported by Lexer.
      EXPECT_EQ(FoundLocation.second, OriginalLocation.second);
    }
  }
}

TEST_F(LexerTest, AvoidPastEndOfStringDereference01) {
  EXPECT_TRUE(Lex("  //  \\\n").empty());
}

TEST_F(LexerTest, AvoidPastEndOfStringDereference02) {
  EXPECT_TRUE(Lex("#include <\\\\").empty());
}

TEST_F(LexerTest, AvoidPastEndOfStringDereference03) {
  EXPECT_TRUE(Lex("#include <\\\\\n").empty());
}

// Clangd uses single-file-parse mode in preamble scan on a truncated buffer.
// An unclosed paren after an undefined identifier must not lex past the eod.
TEST_F(LexerTest, SingleFileUnclosedParenUndefinedId01) {
  PPOpts.SingleFileParseMode = true;
  EXPECT_TRUE(Lex("#if (FOO\n").empty());
}

TEST_F(LexerTest, SingleFileUnclosedParenUndefinedId02) {
  PPOpts.SingleFileParseMode = true;
  CheckLex(R"cc(
    #if (FOO
    int x;
    #endif
  )cc",
           {tok::kw_int, tok::identifier, tok::semi});
}

TEST_F(LexerTest, StringizingRasString) {
  // For "std::string Lexer::Stringify(StringRef Str, bool Charify)".
  std::string String1 = R"(foo
    {"bar":[]}
    baz)";
  // For "void Lexer::Stringify(SmallVectorImpl<char> &Str)".
  SmallString<128> String2;
  String2 += String1.c_str();

  // Corner cases.
  std::string String3 = R"(\
    \n
    \\n
    \\)";
  SmallString<128> String4;
  String4 += String3.c_str();
  std::string String5 = R"(a\


    \\b)";
  SmallString<128> String6;
  String6 += String5.c_str();

  String1 = Lexer::Stringify(StringRef(String1));
  Lexer::Stringify(String2);
  String3 = Lexer::Stringify(StringRef(String3));
  Lexer::Stringify(String4);
  String5 = Lexer::Stringify(StringRef(String5));
  Lexer::Stringify(String6);

  EXPECT_EQ(String1, R"(foo\n    {\"bar\":[]}\n    baz)");
  EXPECT_EQ(String2, R"(foo\n    {\"bar\":[]}\n    baz)");
  EXPECT_EQ(String3, R"(\\\n    \\n\n    \\\\n\n    \\\\)");
  EXPECT_EQ(String4, R"(\\\n    \\n\n    \\\\n\n    \\\\)");
  EXPECT_EQ(String5, R"(a\\\n\n\n    \\\\b)");
  EXPECT_EQ(String6, R"(a\\\n\n\n    \\\\b)");
}

TEST_F(LexerTest, CharRangeOffByOne) {
  std::vector<Token> toks = Lex(R"(#define MOO 1
    void foo() { MOO; })");
  const Token &moo = toks[5];

  EXPECT_EQ(getSourceText(moo, moo), "MOO");

  SourceRange R{moo.getLocation(), moo.getLocation()};

  EXPECT_TRUE(
      Lexer::isAtStartOfMacroExpansion(R.getBegin(), SourceMgr, LangOpts));
  EXPECT_TRUE(
      Lexer::isAtEndOfMacroExpansion(R.getEnd(), SourceMgr, LangOpts));

  CharSourceRange CR = Lexer::getAsCharRange(R, SourceMgr, LangOpts);

  EXPECT_EQ(Lexer::getSourceText(CR, SourceMgr, LangOpts), "MOO"); // Was "MO".
}

TEST_F(LexerTest, FindNextToken) {
  Lex("int abcd = 0;\n"
      "// A comment.\n"
      "int xyz = abcd;\n");
  std::vector<std::string> GeneratedByNextToken;
  SourceLocation Loc =
      SourceMgr.getLocForStartOfFile(SourceMgr.getMainFileID());
  while (true) {
    auto T = Lexer::findNextToken(Loc, SourceMgr, LangOpts);
    ASSERT_TRUE(T);
    if (T->is(tok::eof))
      break;
    GeneratedByNextToken.push_back(getSourceText(*T, *T));
    Loc = T->getLocation();
  }
  EXPECT_THAT(GeneratedByNextToken, ElementsAre("abcd", "=", "0", ";", "int",
                                                "xyz", "=", "abcd", ";"));
}

TEST_F(LexerTest, FindNextTokenIncludingComments) {
  Lex("int abcd = 0;\n"
      "// A comment.\n"
      "int xyz = abcd;\n");
  std::vector<std::string> GeneratedByNextToken;
  SourceLocation Loc =
      SourceMgr.getLocForStartOfFile(SourceMgr.getMainFileID());
  while (true) {
    auto T = Lexer::findNextToken(Loc, SourceMgr, LangOpts, true);
    ASSERT_TRUE(T);
    if (T->is(tok::eof))
      break;
    GeneratedByNextToken.push_back(getSourceText(*T, *T));
    Loc = T->getLocation();
  }
  EXPECT_THAT(GeneratedByNextToken,
              ElementsAre("abcd", "=", "0", ";", "// A comment.", "int", "xyz",
                          "=", "abcd", ";"));
}

TEST_F(LexerTest, FindPreviousToken) {
  Lex("int abcd = 0;\n"
      "// A comment.\n"
      "int xyz = abcd;\n");
  std::vector<std::string> GeneratedByPrevToken;
  SourceLocation Loc = SourceMgr.getLocForEndOfFile(SourceMgr.getMainFileID());
  while (true) {
    auto T = Lexer::findPreviousToken(Loc, SourceMgr, LangOpts, false);
    if (!T.has_value())
      break;
    GeneratedByPrevToken.push_back(getSourceText(*T, *T));
    Loc = Lexer::GetBeginningOfToken(T->getLocation(), SourceMgr, LangOpts);
  }
  EXPECT_THAT(GeneratedByPrevToken, ElementsAre(";", "abcd", "=", "xyz", "int",
                                                ";", "0", "=", "abcd", "int"));
}

TEST_F(LexerTest, FindPreviousTokenIncludingComments) {
  Lex("int abcd = 0;\n"
      "// A comment.\n"
      "int xyz = abcd;\n");
  std::vector<std::string> GeneratedByPrevToken;
  SourceLocation Loc = SourceMgr.getLocForEndOfFile(SourceMgr.getMainFileID());
  while (true) {
    auto T = Lexer::findPreviousToken(Loc, SourceMgr, LangOpts, true);
    if (!T.has_value())
      break;
    GeneratedByPrevToken.push_back(getSourceText(*T, *T));
    Loc = Lexer::GetBeginningOfToken(T->getLocation(), SourceMgr, LangOpts);
  }
  EXPECT_THAT(GeneratedByPrevToken,
              ElementsAre(";", "abcd", "=", "xyz", "int", "// A comment.", ";",
                          "0", "=", "abcd", "int"));
}

TEST_F(LexerTest, CreatedFIDCountForPredefinedBuffer) {
  InitializePP("");
  PP->LexTokensUntilEOF();
  EXPECT_EQ(SourceMgr.getNumCreatedFIDsForFileID(PP->getPredefinesFileID()),
            1U);
}

TEST_F(LexerTest, RawAndNormalLexSameForLineComments) {
  const llvm::StringLiteral Source = R"cpp(
  // First line comment.
  //* Second line comment which is ambigious.
  ; // Have a non-comment token to make sure something is lexed.
  )cpp";
  LangOpts.LineComment = false;
  auto Toks = Lex(Source);
  auto &SM = PP->getSourceManager();
  auto SrcBuffer = SM.getBufferData(SM.getMainFileID());
  Lexer L(SM.getLocForStartOfFile(SM.getMainFileID()), PP->getLangOpts(),
          SrcBuffer.data(), SrcBuffer.data(),
          SrcBuffer.data() + SrcBuffer.size());

  auto ToksView = llvm::ArrayRef(Toks);
  clang::Token T;
  EXPECT_FALSE(ToksView.empty());
  while (!L.LexFromRawLexer(T)) {
    ASSERT_TRUE(!ToksView.empty());
    EXPECT_EQ(T.getKind(), ToksView.front().getKind());
    ToksView = ToksView.drop_front();
  }
  EXPECT_TRUE(ToksView.empty());
}

TEST_F(LexerTest, GetRawTokenOnEscapedNewLineChecksWhitespace) {
  const llvm::StringLiteral Source = R"cc(
  #define ONE \
  1

  int i = ONE;
  )cc";
  std::vector<Token> Toks =
      CheckLex(Source, {tok::kw_int, tok::identifier, tok::equal,
                        tok::numeric_constant, tok::semi});

  // Set up by getting the raw token for the `1` in the macro definition.
  const Token &OneExpanded = Toks[3];
  Token Tok;
  ASSERT_FALSE(
      Lexer::getRawToken(OneExpanded.getLocation(), Tok, SourceMgr, LangOpts));
  // The `ONE`.
  ASSERT_EQ(Tok.getKind(), tok::raw_identifier);
  ASSERT_FALSE(
      Lexer::getRawToken(SourceMgr.getSpellingLoc(OneExpanded.getLocation()),
                         Tok, SourceMgr, LangOpts));
  // The `1` in the macro definition.
  ASSERT_EQ(Tok.getKind(), tok::numeric_constant);

  // Go back 4 characters: two spaces, one newline, and the backslash.
  SourceLocation EscapedNewLineLoc = Tok.getLocation().getLocWithOffset(-4);
  // Expect true (=failure) because the whitespace immediately after the
  // escaped newline is not ignored.
  EXPECT_TRUE(Lexer::getRawToken(EscapedNewLineLoc, Tok, SourceMgr, LangOpts,
                                 /*IgnoreWhiteSpace=*/false));
}

TEST(LexerPreambleTest, PreambleBounds) {
  std::vector<std::string> Cases = {
      R"cc([[
        #include <foo>
        ]]int bar;
      )cc",
      R"cc([[
        #include <foo>
      ]])cc",
      R"cc([[
        // leading comment
        #include <foo>
        ]]// trailing comment
        int bar;
      )cc",
      R"cc([[
        module;
        #include <foo>
        ]]module bar;
        int x;
      )cc",
  };
  for (const auto& Case : Cases) {
    llvm::Annotations A(Case);
    clang::LangOptions LangOpts;
    LangOpts.CPlusPlusModules = true;
    auto Bounds = Lexer::ComputePreamble(A.code(), LangOpts);
    EXPECT_EQ(Bounds.Size, A.range().End) << Case;
  }
}

TEST_F(LexerTest, CheckFirstPPToken01) {
  LangOpts.CPlusPlusModules = true;
  InitializePP("// This is a comment\n"
               "int a;");
  Token Tok;
  PP->Lex(Tok);
  EXPECT_TRUE(Tok.is(tok::kw_int));
  EXPECT_TRUE(PP->getMainFileFirstPPTokenLoc().isValid());
  EXPECT_EQ(PP->getMainFileFirstPPTokenLoc(), Tok.getLocation());
}

TEST_F(LexerTest, CheckFirstPPToken02) {
  LangOpts.CPlusPlusModules = true;
  InitializePP("// This is a comment\n"
               "#define FOO int\n"
               "FOO a;");
  Token Tok;
  PP->Lex(Tok);
  EXPECT_TRUE(Tok.is(tok::kw_int));
  EXPECT_FALSE(Lexer::getRawToken(PP->getMainFileFirstPPTokenLoc(), Tok,
                                  PP->getSourceManager(), PP->getLangOpts(),
                                  /*IgnoreWhiteSpace=*/false));
  EXPECT_TRUE(PP->getMainFileFirstPPTokenLoc() == Tok.getLocation());
  EXPECT_TRUE(Tok.is(tok::hash));
}

TEST_F(LexerTest, CheckFirstPPToken03) {
  LangOpts.CPlusPlusModules = true;
  PreDefines = "#define FOO int\n";
  InitializePP("// This is a comment\n"
               "FOO a;");
  Token Tok;
  PP->Lex(Tok);
  EXPECT_TRUE(Tok.is(tok::kw_int));
  EXPECT_FALSE(Lexer::getRawToken(PP->getMainFileFirstPPTokenLoc(), Tok,
                                  PP->getSourceManager(), PP->getLangOpts(),
                                  /*IgnoreWhiteSpace=*/false));
  EXPECT_TRUE(PP->getMainFileFirstPPTokenLoc() == Tok.getLocation());
  EXPECT_TRUE(Tok.is(tok::raw_identifier));
  EXPECT_TRUE(Tok.getRawIdentifier() == "FOO");
}

TEST_F(LexerTest, FindEndOfIdentifierContinuation) {
  const auto Measure = [&](const StringRef Code,
                           const unsigned Offset) -> unsigned {
    auto Buf = llvm::MemoryBuffer::getMemBuffer(Code);
    SourceMgr.setMainFileID(SourceMgr.createFileID(std::move(Buf)));
    const auto Loc = SourceMgr.getLocForStartOfFile(SourceMgr.getMainFileID())
                         .getLocWithOffset(Offset);
    const auto End =
        Lexer::findEndOfIdentifierContinuation(Loc, SourceMgr, LangOpts);
    const unsigned Length = SourceMgr.getFileOffset(End) - Offset;
    SourceMgr.clearIDTables();
    return Length;
  };

  // ASCII identifiers.
  EXPECT_EQ(Measure("abcd", 0), 4u);       // Full identifier.
  EXPECT_EQ(Measure("abcd", 1), 3u);       // Mid-identifier.
  EXPECT_EQ(Measure("ab12", 1), 3u);       // At digit.
  EXPECT_EQ(Measure("ab cd", 1), 1u);      // At space.
  EXPECT_EQ(Measure("ab+cd", 1), 1u);      // At non-identifier.
  EXPECT_EQ(Measure("ab(cd)", 1), 1u);     // At '('.
  EXPECT_EQ(Measure("ab<cd>(ef)", 1), 1u); // At '<'.
  EXPECT_EQ(Measure("ab{cd}", 1), 1u);     // At '{'.
  EXPECT_EQ(Measure("ab=cd;", 1), 1u);     // At '='.

  // UTF-8 identifier characters.
  LangOpts.CPlusPlus = true;
  EXPECT_EQ(Measure("naïve", 2), 4u); // 'ï' (2 bytes) + "ve".
  EXPECT_EQ(Measure("æon", 0), 4u);   // Starts with 'æ' (2 bytes).

  // Dollar sign (requires DollarIdents).
  LangOpts.DollarIdents = true;
  EXPECT_EQ(Measure("ab$cd", 2), 3u); // '$' is identifier continue.
  LangOpts.DollarIdents = false;
  EXPECT_EQ(Measure("ab$cd", 2), 0u); // '$' is not identifier continue.
}

// U03: -funicode-operators makes a member of the frozen U1 set lex as one
// tok::user_operator token.  The lit test in clang/test/Lexer covers the
// observable token stream; these cover the thing -dump-tokens cannot show --
// that the token's *identity*, its code point, is recoverable from nothing but
// its spelling.
TEST_F(LexerTest, UnicodeOperatorToken) {
  LangOpts.CPlusPlus = true;
  LangOpts.UnicodeOperators = true;

  // "a ⊞ b" spelled directly as UTF-8.
  std::vector<Token> Toks =
      CheckLex("a \xE2\x8A\x9E b",
               {tok::identifier, tok::user_operator, tok::identifier});
  EXPECT_EQ(0x229Eu,
            Lexer::getUserOperatorCodePoint(Toks[1], SourceMgr, LangOpts));
}

TEST_F(LexerTest, UnicodeOperatorAdjacency) {
  LangOpts.CPlusPlus = true;
  LangOpts.UnicodeOperators = true;

  // No whitespace: the operator splits the identifiers, because no U1 code
  // point is XID_Continue (U10).
  std::vector<Token> Toks =
      CheckLex("a\xE2\x8A\x9E"
               "b",
               {tok::identifier, tok::user_operator, tok::identifier});
  EXPECT_EQ(0x229Eu,
            Lexer::getUserOperatorCodePoint(Toks[1], SourceMgr, LangOpts));
}

TEST_F(LexerTest, UnicodeOperatorsAreNeverAPrefixOfEachOther) {
  LangOpts.CPlusPlus = true;
  LangOpts.UnicodeOperators = true;

  // Two operators in a row are two tokens (U1: one code point per token, and
  // no operator is a prefix of another -- there is no maximal munch question).
  std::vector<Token> Toks = CheckLex("\xE2\x8A\x9E\xE2\x8A\x97",
                                     {tok::user_operator, tok::user_operator});
  EXPECT_EQ(0x229Eu,
            Lexer::getUserOperatorCodePoint(Toks[0], SourceMgr, LangOpts));
  EXPECT_EQ(0x2297u,
            Lexer::getUserOperatorCodePoint(Toks[1], SourceMgr, LangOpts));
}

TEST_F(LexerTest, UnicodeOperatorRequiresTheFlag) {
  LangOpts.CPlusPlus = true;
  LangOpts.UnicodeOperators = false;

  for (const Token &Tok : Lex("a \xE2\x8A\x9E b"))
    EXPECT_FALSE(Tok.is(tok::user_operator));
}

TEST_F(LexerTest, UnicodeOperatorExcludedCodePointIsNotAToken) {
  LangOpts.CPlusPlus = true;
  LangOpts.UnicodeOperators = true;

  // U+2212 MINUS SIGN is a named exclusion (confusable with '-'), so it stays
  // out even with the flag on.  U05 gives it a better diagnostic; U03 only has
  // to not mint a token for it.
  for (const Token &Tok : Lex("a \xE2\x88\x92 b"))
    EXPECT_FALSE(Tok.is(tok::user_operator));
}

TEST_F(LexerTest, UnicodeOperatorCodePointFromSpelling) {
  // The decode is total over one-code-point spellings and rejects everything
  // else, which is what lets the token carry no payload.
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\xE2\x8A\x9E"));
  EXPECT_EQ(0x21A6u, Lexer::getUserOperatorCodePoint("\xE2\x86\xA6"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint(""));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\xE2\x8A\x9E\xE2\x8A\x97"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\xE2\x8A"));
}

// U04: a universal-character-name designating a U1 code point *is* that
// operator token (U11).  The decisive property is not that the UCN lexes but
// that it collapses to the same scalar value the glyph does -- the code point
// is the operator's identity everywhere downstream (DeclarationName, mangling,
// printing, serialization), so a UCN that lexed to a *different* identity
// would look perfectly correct under -dump-tokens and be wrong everywhere
// else.  These cases assert the identity, not the token kind.
TEST_F(LexerTest, UnicodeOperatorCodePointFromUCNSpelling) {
  // Every spelling the lexer can produce outside a literal, and each one
  // answers with the scalar value it designates -- no normalization (U§8).
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\u229E"));
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\U0000229E"));
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\u{229E}"));
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\N{SQUARED PLUS}"));
  EXPECT_EQ(0x2297u, Lexer::getUserOperatorCodePoint("\\N{CIRCLED TIMES}"));
  // Loose matching, in the same strict-then-loose order tryReadNamedUCN uses
  // (it diagnoses a loose match and recovers to it), so the lexer and this
  // decode cannot disagree about which name is which code point.
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\N{squared plus}"));
  // Lowercase hex, and a code point outside the BMP (not a U1 member, but the
  // decode must not be BMP-limited).
  EXPECT_EQ(0x229Eu, Lexer::getUserOperatorCodePoint("\\u229e"));
  EXPECT_EQ(0x1D400u, Lexer::getUserOperatorCodePoint("\\U0001D400"));

  // Still total: malformed spellings answer 0 rather than aborting, so a
  // caller may hand this an unvalidated string (clang::expandUCNs may not).
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u22"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u229EX"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\U229E"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u{}"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u{229E"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\u{ZZZ}"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\N{NOT A CHARACTER NAME}"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\N{SQUARED PLUS"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\x229E"));
  // Surrogates and out-of-range values are not scalar values.
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\uD800"));
  EXPECT_EQ(0u, Lexer::getUserOperatorCodePoint("\\U00110000"));
}

TEST_F(LexerTest, UnicodeOperatorUCNSpellingsAreOneOperator) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlus23 = true;
  LangOpts.UnicodeOperators = true;

  // Four spellings of U+229E, one identity.  The glyph is included so the
  // comparison is against the thing the UCN has to equal, not against a
  // constant this test wrote down.
  for (StringRef Source :
       {"a \xE2\x8A\x9E b", "a \\u229E b", "a \\U0000229E b",
        "a \\u{229E} b", "a \\N{SQUARED PLUS} b"}) {
    std::vector<Token> Toks = CheckLex(
        Source, {tok::identifier, tok::user_operator, tok::identifier});
    ASSERT_EQ(3u, Toks.size()) << Source;
    EXPECT_EQ(0x229Eu,
              Lexer::getUserOperatorCodePoint(Toks[1], SourceMgr, LangOpts))
        << Source;
    ResetPP();
  }
}

TEST_F(LexerTest, UnicodeOperatorUCNAdjacency) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlus23 = true;
  LangOpts.UnicodeOperators = true;

  // The trap this case exists for: the identifier-continuation path rejects a
  // U1 code point for *classification* and then consumes it anyway "for
  // recovery purposes", so without the early return in
  // tryConsumeIdentifierUCN the whole of `a⊞b` would be one identifier.
  // -dump-tokens cannot see this -- it runs with isPreprocessedOutput() set,
  // which disables that recovery -- so the assertion has to be made here,
  // under an ordinary Preprocessor.
  for (StringRef Source : {"a\\u229E"
                           "b",
                           "a\\U0000229E"
                           "b",
                           "a\\N{SQUARED PLUS}b"}) {
    std::vector<Token> Toks = CheckLex(
        Source, {tok::identifier, tok::user_operator, tok::identifier});
    ASSERT_EQ(3u, Toks.size()) << Source;
    EXPECT_EQ(0x229Eu,
              Lexer::getUserOperatorCodePoint(Toks[1], SourceMgr, LangOpts))
        << Source;
    ResetPP();
  }
}

TEST_F(LexerTest, UnicodeOperatorUCNRequiresTheFlag) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlus23 = true;
  LangOpts.UnicodeOperators = false;

  for (StringRef Source : {"a \\u229E b", "a \\N{SQUARED PLUS} b"}) {
    for (const Token &Tok : Lex(Source))
      EXPECT_FALSE(Tok.is(tok::user_operator)) << Source;
    ResetPP();
  }
}

TEST_F(LexerTest, UnicodeOperatorUCNOfExcludedCodePointIsNotAToken) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlus23 = true;
  LangOpts.UnicodeOperators = true;

  // U+2212 MINUS SIGN is a named exclusion (confusable with '-').  Spelling it
  // as a UCN must not be a way in: the exclusion is a property of the code
  // point, and the UCN path asks the same classification helper the glyph path
  // asks.  U05 gives it a better diagnostic; U04 only has to keep it out.
  for (StringRef Source : {"a \\u2212 b", "a \\N{MINUS SIGN} b"}) {
    for (const Token &Tok : Lex(Source))
      EXPECT_FALSE(Tok.is(tok::user_operator)) << Source;
    ResetPP();
  }
}

// U05: a named exclusion neither forms an operator token nor is absorbed into
// an adjacent identifier.  The second half is the one a lit test cannot make:
// -dump-tokens and -E run with Preprocessor::isPreprocessedOutput() set, which
// already suppresses the "carry on as if the codepoint was valid for recovery
// purposes" path, so only an ordinary Preprocessor shows the difference.  Same
// shape as UnicodeOperatorAdjacency (U03) and UnicodeOperatorUCNAdjacency
// (U04), and deliberately so: an excluded code point tokenizes exactly like an
// included one, it just has no meaning.
TEST_F(LexerTest, UnicodeOperatorExcludedCodePointEndsAnIdentifier) {
  LangOpts.CPlusPlus = true;
  LangOpts.CPlusPlus23 = true;
  LangOpts.UnicodeOperators = true;

  // Spaced, unspaced, and spelled as a universal-character-name: one shape.
  // The assertion is the *length* of the leading identifier -- one byte, "a".
  // Absorbing the excluded code point would give a single identifier spelled
  // "a−b" (or "a−b"), which is what happened before U05 and what
  // -dump-tokens cannot show.  LexTokensUntilEOF used to stop at the
  // tok::unknown and now stops only at tok::eof, so the excluded code point
  // and the identifier after it come back too, as a token each.
  for (StringRef Source :
       {"a \xE2\x88\x92 b", "a\xE2\x88\x92 b", "a \xE2\x88\x92\x62",
        "a\xE2\x88\x92\x62", "a \\u2212 b", "a\\u2212b",
        "a\\N{MINUS SIGN}b"}) {
    std::vector<Token> Toks =
        CheckLex(Source, {tok::identifier, tok::unknown, tok::identifier});
    ASSERT_EQ(3u, Toks.size()) << Source;
    EXPECT_EQ(1u, Toks[0].getLength()) << Source;
    EXPECT_EQ(1u, Toks[2].getLength()) << Source;
    ResetPP();
  }
}

} // anonymous namespace
