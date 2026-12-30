/*
 * FilesystemTest.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "StdInc.h"

#include "../../lib/ExceptionsCommon.h"
#include "../../lib/filesystem/CCompressedStream.h"
#include "../../lib/filesystem/CFilesystemLoader.h"
#include "../../lib/filesystem/CMemoryStream.h"
#include "../../lib/filesystem/CZipLoader.h"
#include "../../lib/filesystem/CZipSaver.h"
#include "../../lib/filesystem/ResourcePath.h"

namespace test
{

namespace
{

/// Buffered stream over ten bytes, as zip and gzip entries are
class TenByteStream : public CBufferedStream
{
	si64 sent = 0;

protected:
	si64 readMore(ui8 * data, si64 size) override
	{
		const si64 count = std::min<si64>(size, 10 - sent);
		std::fill_n(data, count, ui8{1});
		sent += count;
		return count;
	}
};

}

TEST(InputStreamTest, BufferedStreamReadReturnsOnlyBytesRead)
{
	TenByteStream stream;
	std::array<ui8, 16> data{};

	EXPECT_EQ(stream.read(data.data(), 8), 8);
	EXPECT_EQ(stream.read(data.data(), 8), 2);
	EXPECT_EQ(stream.read(data.data(), 8), 0);
	EXPECT_EQ(stream.tell(), 10);
}

TEST(InputStreamTest, MemoryStreamStaysAtEndAfterShortRead)
{
	const std::array<ui8, 10> content{};
	CMemoryStream stream(content.data(), content.size());
	std::array<ui8, 16> data{};

	EXPECT_EQ(stream.read(data.data(), 16), 10);
	EXPECT_EQ(stream.tell(), 10);
	EXPECT_EQ(stream.read(data.data(), 16), 0);
}

class FilesystemTest : public ::testing::Test
{
	boost::filesystem::path directory;

protected:
	const boost::filesystem::path & getDirectory() const
	{
		return directory;
	}

	void SetUp() override
	{
		directory = boost::filesystem::current_path()
			/ boost::filesystem::unique_path("vcmi-filesystem-%%%%-%%%%-%%%%-%%%%");
		ASSERT_TRUE(boost::filesystem::create_directory(directory));
	}

	void TearDown() override
	{
		boost::filesystem::remove_all(directory);
	}
};

TEST_F(FilesystemTest, DamagedZipEntryReadsAsEmpty)
{
	const auto archive = getDirectory() / "damaged.zip";
	const std::string name = "entry.txt";
	{
		CZipSaver saver(std::make_shared<CDefaultIOApi>(), archive);
		const std::string content(100, 'a');
		saver.addFile(name)->write(reinterpret_cast<const ui8 *>(content.data()), content.size());
	}

	// the data follows the 30-byte local header, the name and the extra field; 0x07 is a reserved deflate block type
	std::fstream file(archive.c_str(), std::ios::binary | std::ios::in | std::ios::out);
	file.seekg(28);
	const int extraLength = file.get();
	file.seekp(30 + name.size() + extraLength);
	file.put(0x07);
	file.close();

	CZipLoader loader("", archive);
	auto stream = loader.load(ResourcePath(name));
	std::array<ui8, 16> data{};

	EXPECT_EQ(stream->read(data.data(), data.size()), 0);
	EXPECT_EQ(stream->tell(), 0);
	EXPECT_THROW(loader.load(ResourcePath(name))->readAll(), DataLoadingException);
}

TEST_F(FilesystemTest, RemovesResourceAndUpdatesIndex)
{
	CFilesystemLoader loader("Test/", getDirectory());
	const ResourcePath resource("Test/example.txt");

	ASSERT_TRUE(loader.createResource("Test/example.txt"));
	ASSERT_TRUE(loader.existsResource(resource));
	ASSERT_TRUE(boost::filesystem::exists(getDirectory() / "example.txt"));

	EXPECT_TRUE(loader.removeResource(resource));
	EXPECT_FALSE(loader.existsResource(resource));
	EXPECT_FALSE(boost::filesystem::exists(getDirectory() / "example.txt"));
}

TEST_F(FilesystemTest, DoesNotCreateResourceOutsideOfDirectory)
{
	const auto loaderDirectory = getDirectory() / "loader";
	ASSERT_TRUE(boost::filesystem::create_directory(loaderDirectory));
	CFilesystemLoader loader("Test/", loaderDirectory);

	EXPECT_FALSE(loader.createResource("Test/../example.txt"));
	EXPECT_FALSE(loader.createResource("Test/folder/../../example.txt"));
	EXPECT_FALSE(loader.createResource("Test/" + (getDirectory() / "example.txt").string()));
	EXPECT_FALSE(boost::filesystem::exists(getDirectory() / "example.txt"));

	EXPECT_TRUE(loader.createResource("Test/folder/example.txt"));
	EXPECT_TRUE(boost::filesystem::exists(loaderDirectory / "folder" / "example.txt"));
}

TEST_F(FilesystemTest, FindsFileWithRepeatedExtensionByItsName)
{
	CFilesystemLoader loader("Test/", getDirectory());
	ASSERT_TRUE(loader.createResource("Test/example.h3m.h3m"));

	const ResourcePath storedName(ResourcePath("Test/example.h3m.h3m").getOriginalName(), EResType::MAP);
	EXPECT_TRUE(loader.existsResource(storedName));
}

TEST(ResourcePathTest, KeepsExtensionOfDifferentType)
{
	EXPECT_EQ(ResourcePath("Fonts/CALLI10R.FNT.txt").getName(), "FONTS/CALLI10R.FNT");
}

}
