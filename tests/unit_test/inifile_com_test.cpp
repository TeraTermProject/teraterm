#include <chrono>
#include <climits>
#include <string>
#include <locale.h>
#include <stdio.h>
#include <windows.h>
#include <gtest/gtest.h>
#include "asprintf.h"
#include "win32helper.h"
#include "inifile_com.h"

/**
 *	プログラム全体の初期化
 *	すべてのテストの前に1回だけ SetUp() が呼ばれる
 */
class GlobalEnvironment : public ::testing::Environment {
public:
	void SetUp() override
	{
		// wprintf() で日本語などを表示できるようにする
		setlocale(LC_ALL, "");
	}
};

static ::testing::Environment *const global_environment =
	::testing::AddGlobalTestEnvironment(new GlobalEnvironment);

/**
 *	テストごとにカレントフォルダへ ini ファイルを用意する
 *	ファイル名は "inifile_com_test_(テスト名).ini"
 */
class IniFileTest : public ::testing::Test {
protected:
	std::wstring filename;

	/**
	 *	ini ファイルのフルパスを作る
	 *
	 *	@param	test_name	テスト名
	 *	@return	フルパス
	 *			エラーのとき空文字列
	 */
	static std::wstring CreateIniPath(const char *test_name)
	{
		wchar_t *ini_name;
		aswprintf(&ini_name, L"inifile_com_test_%hs.ini", test_name);
		if (ini_name == NULL) {
			return L"";
		}
		// 相対パスなので、カレントフォルダからのフルパスになる
		wchar_t *fullpath;
		hGetFullPathNameW(ini_name, &fullpath, NULL);
		free(ini_name);
		if (fullpath == NULL) {
			return L"";
		}
		std::wstring r = fullpath;
		free(fullpath);
		return r;
	}

	// 最初のテストの前に1回だけ実行
	static void SetUpTestSuite()
	{
		wchar_t *dir;
		hGetCurrentDirectoryW(&dir);
		const std::wstring ini = CreateIniPath("(test name)");
		wprintf(L"current folder: %s\n", dir != NULL ? dir : L"(error)");
		wprintf(L"ini file      : %s\n", ini.c_str());
		free(dir);
	}

	void SetUp() override
	{
		const ::testing::TestInfo *info =
			::testing::UnitTest::GetInstance()->current_test_info();
		filename = CreateIniPath(info->name());
		ASSERT_FALSE(filename.empty());

		// ファイルがあれば消す (前回の実行で残っていることがある)
		DeleteFileW(filename.c_str());
	}

	void TearDown() override
	{
		SetReadOnly(false);
		DeleteFileW(filename.c_str());
	}

	bool Exists() const
	{
		return GetFileAttributesW(filename.c_str()) !=
			INVALID_FILE_ATTRIBUTES;
	}

	// 読み取り専用にすると WritePrivateProfileStringW() が失敗する
	// 書き込みが行われなかったことの確認に使う
	void SetReadOnly(bool on)
	{
		SetFileAttributesW(
			filename.c_str(),
			on ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL);
	}

	BOOL Write(const wchar_t *app, const wchar_t *key, const wchar_t *str)
	{
		return WritePrivateProfileStringWifNeeded(
			app, key, str, filename.c_str());
	}

	// キーがないときは "<none>" を返す
	std::wstring Read(const wchar_t *app, const wchar_t *key)
	{
		wchar_t *str = NULL;
		hGetPrivateProfileStringW(
			app, key, L"<none>", filename.c_str(), &str);
		std::wstring r = str != NULL ? str : L"";
		free(str);
		return r;
	}
};

// ファイルがないとき、ファイルを作ってキーを書き込む
TEST_F(IniFileTest, NewFile)
{
	ASSERT_FALSE(Exists());
	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	EXPECT_TRUE(Exists());
	EXPECT_EQ(L"VALUE", Read(L"APP", L"KEY"));
}

// ファイルがあってキーがないとき、キーを追加する
TEST_F(IniFileTest, AddKey)
{
	ASSERT_TRUE(Write(L"APP", L"KEY1", L"VALUE1"));
	EXPECT_TRUE(Write(L"APP", L"KEY2", L"VALUE2"));
	EXPECT_TRUE(Write(L"APP2", L"KEY1", L"VALUE3"));
	EXPECT_EQ(L"VALUE1", Read(L"APP", L"KEY1"));
	EXPECT_EQ(L"VALUE2", Read(L"APP", L"KEY2"));
	EXPECT_EQ(L"VALUE3", Read(L"APP2", L"KEY1"));
}

// 値が違うとき、書き込む
TEST_F(IniFileTest, Update)
{
	ASSERT_TRUE(Write(L"APP", L"KEY", L"VALUE1"));
	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE2"));
	EXPECT_EQ(L"VALUE2", Read(L"APP", L"KEY"));
}

// 値が同じとき、書き込まない
TEST_F(IniFileTest, SameValueIsNotWritten)
{
	ASSERT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	SetReadOnly(true);
	// 読み取り専用のファイルには書き込めないことを確認しておく
	ASSERT_FALSE(WritePrivateProfileStringW(
		L"APP", L"KEY", L"OTHER", filename.c_str()));

	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	EXPECT_EQ(L"VALUE", Read(L"APP", L"KEY"));
}

/**
 *	実行速度の計測
 *	キーを順に書き込む、count 回書き込むか limit_ms を過ぎたら終わる
 *
 *	@param	use_if_needed	TRUE	WritePrivateProfileStringWifNeeded()
 *							FALSE	WritePrivateProfileStringW()
 *	@param	shift			値をずらす量
 *	@param	count			[in]	書き込む回数の上限
 *							[out]	書き込んだ回数
 *	@param	limit_ms		時間の上限(ms)、0 のとき上限なし
 *	@return	かかった時間(ms)
 */
static long long WriteAll(const wchar_t *filename, BOOL use_if_needed,
						  int shift, int *count, long long limit_ms)
{
	const auto start = std::chrono::steady_clock::now();
	long long ms = 0;
	int i;
	for (i = 0; i < *count; i++) {
		wchar_t *app = NULL;
		wchar_t *key = NULL;
		wchar_t *value = NULL;
		aswprintf(&app, L"APP%d", i);
		aswprintf(&key, L"KEY%d", i);
		aswprintf(&value, L"VALUE%d", i + shift);
		BOOL r;
		if (use_if_needed) {
			r = WritePrivateProfileStringWifNeeded(app, key, value, filename);
		}
		else {
			r = WritePrivateProfileStringW(app, key, value, filename);
		}
		EXPECT_TRUE(r) << "i=" << i << " error=" << GetLastError();
		free(app);
		free(key);
		free(value);

		const auto elapsed = std::chrono::steady_clock::now() - start;
		ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			elapsed).count();
		if (limit_ms != 0 && ms >= limit_ms) {
			i++;
			break;
		}
	}
	*count = i;

	printf(".");
	fflush(stdout);

	return ms;
}

TEST_F(IniFileTest, Performance)
{
	const wchar_t *f = filename.c_str();
	// 最初の計測を行う時間(ms)
	const long long measure_ms = 3 * 1000;

	// 2つの関数を同じ条件で計測する
	//   add    ファイルがない状態から書き込む
	//   same   add と同じ値を書き込む
	//   update add と違う値を書き込む

	// WritePrivateProfileStringW()
	//   add は measure_ms の間に書き込めた回数を数える
	//   その回数を、ほかの計測の回数にする
	ASSERT_FALSE(Exists());
	int count = INT_MAX;
	const long long api_add = WriteAll(f, FALSE, 0, &count, measure_ms);
	ASSERT_GT(count, 0);
	const long long api_same = WriteAll(f, FALSE, 0, &count, 0);
	const long long api_update = WriteAll(f, FALSE, 1, &count, 0);

	// ファイルがない状態に戻す
	ASSERT_TRUE(DeleteFileW(f));
	ASSERT_FALSE(Exists());

	// WritePrivateProfileStringWifNeeded()
	const long long add = WriteAll(f, TRUE, 0, &count, 0);
	const long long same = WriteAll(f, TRUE, 0, &count, 0);
	const long long update = WriteAll(f, TRUE, 1, &count, 0);

	printf("\n");
	printf("count %d\n", count);
	printf("WritePrivateProfileStringW()\n");
	printf("  add    (no file)      %5lld ms\n", api_add);
	printf("  same   (all write)    %5lld ms\n", api_same);
	printf("  update (all write)    %5lld ms\n", api_update);
	printf("WritePrivateProfileStringWifNeeded()\n");
	printf("  add    (no file)      %5lld ms\n", add);
	printf("  same   (no write)     %5lld ms\n", same);
	printf("  update (all write)    %5lld ms\n", update);

	// 最初と最後のキーを確認する
	wchar_t *app = NULL;
	wchar_t *key = NULL;
	wchar_t *value = NULL;
	aswprintf(&app, L"APP%d", count - 1);
	aswprintf(&key, L"KEY%d", count - 1);
	aswprintf(&value, L"VALUE%d", count);
	EXPECT_EQ(L"VALUE1", Read(L"APP0", L"KEY0"));
	EXPECT_EQ(value, Read(app, key));
	free(app);
	free(key);
	free(value);
}
